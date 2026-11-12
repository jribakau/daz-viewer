# Ideas from NVIDIA's Falcor

Candidate techniques for the renderer (`native/vk_gltf_renderer`), found on 2026-11-06 by reading
NVIDIA's Falcor 9.0 ([NVIDIAGameWorks/Falcor](https://github.com/NVIDIAGameWorks/Falcor), commit
759aad0 of 2026-09-21) against ours. Eight readers each took one area: path tracer core, light
sampling, ReSTIR PT, materials, volumes and displacement, scene and textures, denoising and post,
debugging and testing. For each idea a second reader opened the cited code in both trees and kept it
only if Falcor really does it, we really don't, and it can pay in the user's scenes. A completeness
pass then read what the eight had missed: the importers, ray-tracing validation, pipeline flags and
a scene-reload test. Of 94 proposals the checks dropped 7 (the warp profiler came back through the
completeness pass), and ideas found in more than one area were merged: 78 entries below.

**Nothing here is measured** unless it says so. Each entry says how its numbers were obtained
(measured, an offline estimate on the user's own assets, or read from code) and how to check it.
Renders, render tests and the harness run only on request. An entry taken up moves to
[improvements.md](improvements.md), the backlog, and [pipeline-roadmap.md](pipeline-roadmap.md) is
the order work is done in. Code is referenced by symbol. Falcor paths are relative to its `Source/`.
Ours are relative to `native/vk_gltf_renderer/` (`nvshaders/` is `native/nvpro_core2/nvshaders/`)
unless they start with `src/lib/`, `src-tauri/` or `docs/`.

**License:** Falcor is BSD-3-Clause, so code taken from it keeps NVIDIA's notice. The DLSS, RTXDI,
NRD and RTXGI SDKs it links to have licenses of their own, and the RTXDI SDK is not in the clone.

Difficulty: **Easy**, **Moderate**, **Hard** or **Hardest**, each with what makes it so.

---

## Ranked picks

Ordered by what they give for the work. All were read from code and checked in both trees; from
2026-11-06 they are built in this order, each marked done where it is.

1. **Casino Strip's emitters, three entries in this order** (*all three done 2026-11-06*). First, *Rebuild
   the light table when an emissive texture lands* (Easy). Then *Light weights for BC7-cooked emissive
   maps* (Easy). Then *Light weights from each triangle's own texels* (Moderate).
   - Every cooked DAZ emission mask weighs as if it were white: `imageMeanLuminance` returns -1 for
     block formats, and `emissiveLightScale` then uses 1.
   - Inside an emitter, an offline estimate on 7TEST's own meshes and masks puts 76–99% of a
     facade's light samples on black texels today, and 0–14% with per-triangle weights.
2. **Pick lobes by what they carry**, together with **Sheen that takes from the base only what it
   reflects**: Easy each, Moderate as a pair. On a dark garment the Latex, Glossy and Leather looks'
   coat gets about 5% of the reflection samples. The sheen half closes the open bug M47. *Done 2026-11-06.*
3. **A bounce leaves on the side its lobe says** (Easy, *done 2026-11-06*). Bounce light stops leaking through thin
   cloth and lash sheets, and into bodies, where a normal or detail map tilts the shading normal.
4. **Solid bottles and glasses refract** (Moderate, *done 2026-11-06*, behind the Render tab's Solid glass). In the club, 53 of 93 refractive materials have
   DAZ's Thin Walled off, and we render all of them as flat film.
5. **False-colour exposure view** and **A wipe against a kept frame** (Easy, both *done 2026-11-06*). Two tools for the
   user's own eye: what clips and where a face sits in stops, and any change side by side.
6. **Specular motion vectors, step 0** (Easy alone, *done 2026-11-06*). A fixed cornea hit distance for DLSS-RR, so
   every figure's catchlight stays put while the view moves.
7. **The receiver's cosine in the light tree's estimate** (Easy, *done 2026-11-06*). A few instructions a node, for
   lights near a surface's horizon.
8. **Light samples through frosted thin glass** (Easy, *done 2026-11-06*) and **Thin-walled glass reflects like a
   pane** (Moderate, *done 2026-11-06*): the club's frosted bulbs, lamp glass and candle flames.
9. **Constant textures shrink to one block** (Easy, *done 2026-11-06*) and **Identical props share one mesh and BLAS**
   (Moderate, *done 2026-11-06*). Measured: 26 constant files in the user's texture cache, 424 MiB when resident
   (27 of 1811 and 374 MiB at the build).
   Offline estimate: about 170 MB of the club's prop geometry is repeated copies (103 of its 117 copies share at
   the build, 2.18M triangles).
10. **Skin that comes back at its colour map, face-on** (Moderate, *done 2026-11-06*, behind the Render tab's
    Skin at its map). Front-lit skin is measured 6–15% darker than its colour map; a fit against our own
    walk corrects it, behind a switch.
11. **Three test tools** (Easy, *all three done 2026-11-06*): a check of the C++ against the Slang struct layouts, a bit-exact
    gate for changes that must not move a pixel, and an error-against-reference script.
12. **Haze in the air, lit by the scene's own lights** (Moderate, *done 2026-11-06*, the Light tab's
    Haze). This is the most interesting new look: beams and halos in the club and the casino. Off by
    default.

Light reuse (ReSTIR) stays parked. Its section lists what Falcor has for each of the conditions set
on 11-05 for bringing it back: spatial reuse with pairwise weights, a duplication map as the
boiling guard, and light tiles as the cheap candidates.

## The no-brainers

Cheap, low risk, clear payoff. By theme, best first.

**Light sampling and emitters**

- **Rebuild the light table when an emissive texture lands** (Easy): When an emissive texture lands late, read the table's own weight on the BSDF-hit side and rebuild the table once, so the two MIS sides stop disagreeing and biasing textured emitters.
- **Light weights for BC7-cooked emissive maps** (Easy): Have the cooker write each map's linear mean into the KTX2 so BC7 emission masks stop weighing as all white; light shares between Casino's emitters move several-fold.
- **The receiver's cosine in the light tree's estimate** (Easy): Add Falcor's receiver-cosine bound to the light tree's node estimate and the punctual pick: a few instructions a score for a modest, unmeasured noise cut where lights sit near a surface's horizon.

**Materials and BSDFs**

- **Pick lobes by what they carry** (Easy): Pick a lobe by the light it returns, not by its layer weight, so dark glossy surfaces (latex, leather, polished dark floors) stop sending 95% of their reflection samples to a near-black base.
- **Sheen that takes from the base only what it reflects** (Easy): Charge the base only what the sheen reflects, from a baked albedo table, which closes M47: the Velvet look and the Clothes tab's sheen add a rim instead of greying or dimming the fabric.
- **Bounded VNDF sampling on the spherical-cap sampler** (Easy): Bounded VNDF built on Falcor's spherical-cap sampler: fewer rough-reflection samples lost below the horizon along silhouettes; variance only, and already on the Unreal list. *Done 2026-11-07.*
- **A BSDF viewer on the CPU: lobe slices and a furnace ball** (Easy, done 2026-11-11): An fv_parity step that draws lobe slices and furnace balls from the CPU closure, so every material change gets a before-and-after picture without a render.

**Path tracer core and glass**

- **A bounce leaves on the side its lobe says** (Easy): Reject a bounce that leaves on the wrong side of the face, so bounce light stops leaking through thin cloth and lash sheets and into bodies (3% of diffuse samples at a 20° tilt, 15% at 45°; corrected 11-06). *Done 2026-11-06.*
- **No shadow ray at clear glass, tear films and smooth metal** (Easy): Skip the near-zero-weight shadow ray at perfectly smooth glass, tear films and metal, with explicit bookkeeping for the weights at the next hit; unbiased, guessed at 1-3% of a club frame, more in eye close-ups. *Done 2026-11-07.*
- **Light samples through frosted thin glass** (Easy): Let rough thin transmission sample lights on its far side, so 1TEST's frosted bulbs and candle flames come from light samples, not lucky bounces.
- **Tell the driver there are no AABBs and no recursion** (Easy): Set SKIP_AABBS and a recursion depth of 1 on the RT pipelines: harmless to the picture, expected to be neutral on Ada, kept if a timing shows no loss. *Measured and rejected 2026-11-07: no gain, the moving frame 0.6-0.7 ms slower in both rounds.*

**Denoiser guides and post**

- **Under water, the guide point at the depth the eye sees** (Easy): Put the see-through guide point under Ground = Water at its apparent depth (s/1.33), so the floor and submerged legs hold under DLSS-RR instead of trailing. *Done 2026-11-07.*
- **Behind glass, a surface keeps its metal and its gloss** (Easy): Describe a surface seen through glass by its diffuse and specular albedo, as when seen directly, so metal behind a window isn't demodulated as texture. *Done 2026-11-07.*

**Debug views and tools in the app**

- **False-colour exposure view** (Easy): A Display mode that paints exposure stops in false colour, so the user reads clipped lights and a face's exposure off the frame; it is one post-process branch and changes nothing in the trace.
- **A wipe against a kept frame** (Easy): Snapshot a converged still and drag a divider between it and the live image, so the user judges any change side by side; raw against denoised can come later.
- **Display views for material, instance, mesh density and back-facing normals** (Easy, *done 2026-11-08*, Display's second row): Material, instance, mesh-density, back-facing-normal and shading-path views, added as cases in the existing visualize switch and reached from the Display menu.
- **A map of where each pixel of a still stopped** (Easy, done 2026-11-11): Keep each still pixel's sample count in the sign of the convergence image and show it as a map, so the adaptive stop's settings are set on evidence.
- **Pixel readout: what is at this pixel, and how bright** (Moderate): A readout of a pixel's evaluated material and its radiance in cd/m²: first a texel readback beside the existing pick, then a one-thread flag mode next to the camera-medium probe. *Done 2026-11-07.*
- **Driver ray-tracing validation behind FV_RTV** (Easy, *done 2026-11-10*): Turn on VK_NV_ray_tracing_validation under an FV_RTV switch, so misuse of acceleration structures is logged and kept in the crash trail before the device is lost.
- **Count and locate the samples the NaN guard throws away** (Easy, done 2026-11-11): Count and locate the non-finite samples the guard sets to zero, and check the DLSS guide writes that have no guard, through one shared debug buffer.
- **Per-pixel GPU time from the shader clock** (Easy, *done 2026-11-08*, Display › Time): A heat map of each pixel's thread time from VK_KHR_shader_clock, in its own debug variant, that shows in one run where a frame's cost lands.
- **Per-pixel path statistics: where a frame's rays and steps go** (Easy): Counts of rays by kind, path vertices, fibre events and walk steps, per pixel and per frame, in a debug variant, so one counted frame replaces a run per toggle.

**Testing and measurement**

- **Check the C++ and Slang struct layouts against each other** (Easy): A gtest that reflects each shared struct as the shaders read it and names any field whose offset or size differs from the host's, so a misplaced field fails a test instead of reaching the user as a wrong look.
- **A bit-exact gate for changes that must not move a pixel** (Easy): One script that renders a few fixed views headless and says whether a refactor left them bit-identical, with a difference map when not, replacing the ad hoc A/B done for every perf change.
- **A standing error-against-reference script** (Easy): A kept script that measures relMSE against a cached converged reference at several sample counts, so every sampling decision (ReSTIR, light tree, guiding, roulette) is judged by error at equal time on the user's scenes.
- **FLIP maps for image pairs with the same noise** (Easy): NVlabs' FLIP on same-seed or converged .hdr pairs gives a map of where a change shows (pores, lashes, flakes, strands) that the 96x54 pooled mean averages away; it does not replace the noise-tolerant gate.

**Scene, memory and load**

- **Constant textures shrink to one block** (Easy): Cooked maps that hold one value everywhere load as a single 4x4 block: 26 such files in the user's cache, 424 MiB when resident, with nothing visible lost.
- **EXR domes with NaN, Inf or negative texels** (Easy, done 2026-11-11): Clean non-finite and negative texels in the environment's existing load loop, so one bad texel in an EXR dome can't stop the dome lighting anything.

**Haze, volumes, displacement and strands**

- **DAZ displacement maps as shading relief** (Easy): Bake DAZ's Displacement Strength maps into the normal map, the way a bump map already is: relief on 969 library surface instances at no frame cost, but only seam grooves in the test scenes. *Done 2026-11-07.*

**Light and path reuse (ReSTIR)**

- **Debug view: how far a reused sample was copied, how long it lived** (Easy): A view of each reused sample's copies and age: the first tool to build if reuse work resumes, and worth nothing while it stays compiled out.

## The interesting ones

Bigger or less certain, worth knowing. By theme, best first.

**Light sampling and emitters**

- **Light weights from each triangle's own texels** (Moderate): Weigh each emissive triangle by its own texels so Casino Strip's light samples stop landing on the black parts of its facade masks (offline: 76-99% of samples on black today, 0-14% after).
- **Split big emitters into light-tree leaves of their own** (Moderate): Split building-sized emitters into SAOH sub-leaves with their own bounds and cones, so a point on the street samples the signs near it; pays only after per-triangle weights. *Measured and rejected 2026-11-08: 7TEST's noise rose 43-57% with the split.*
- **Refit the light tree when an emitter moves** (Moderate): On a rigid emitter move, refit the moved leaf and its ancestors and upload only the group table, instead of rebuilding every emissive triangle each frame of a drag.
- **Self-contained emissive triangle records** (Moderate): Bake world-space vertices and UVs into emissive records so a light sample is one load, not a chain; its share of the frame is unknown and likely small, so measure first.
- **A cheap RIS target, the full material only for the kept sample** (Moderate): Weigh RIS candidates with a Lambert + GGX stand-in and run the full layered material only on the kept one; it matters only if light reuse returns.
- **Pre-drawn light tiles as cheap candidates** (Hard): Light samples drawn into tiles each frame as cheap RIS candidates, the ingredient a full ReSTIR needs; Hard, and on its own it repeats the 11-05 loss.

**Materials and BSDFs**

- **Skin that comes back at its colour map, face-on** (Moderate): Fit the skin's albedo inversion against our own walk, so front-lit skin comes back at its colour map instead of 6-15% darker; a look change on every figure, behind a switch.
- **A ground truth for the coat's darkening** (Moderate, *done 2026-11-09*, tests only): A test-only layered-BSDF walk as ground truth for the coat, to tell whether the darkening on 1,200 coated surfaces (about 25% on a mid colour) is physics, and to fit its K. *It is physics, and K stays; the gap is elsewhere: a base with its own reflection, seen unbent under the coat.*
- **Metals with an edge tint** (Moderate, *done 2026-11-07*, Material tab › Surface › Metal or Brushed, then a metal): An F82 edge tint, or a measured conductor Fresnel, behind named-metal presets: a hue shift at the rim of gold and copper, small by eye.
- **Fit old-shader highlights instead of matching them by eye** (Moderate): Fit the glossiness mapping for about 2,140 3Delight-era surfaces offline, against a re-derived reference, instead of the curve matched by eye today.

**Path tracer core and glass**

- **Solid bottles and glasses refract: honour Iray Uber's Thin Walled** (Moderate): Read Iray Uber's Thin Walled, so the club's 53 and the apartment's 5 solid glass materials refract as closed solids instead of reading as flat cellophane.
- **Thin-walled glass reflects like a pane: both faces count** (Moderate): Plate Fresnel for thin-walled panes: 7.7% reflection head-on instead of 4%, so the club's lamp glass and 7TEST's car windows read as glass.
- **Shadow rays as inline ray queries inside the RT pipeline** (Easy, *done 2026-11-08*, the default): Run shadow rays as inline ray queries inside the RT pipeline: a one-switch timing A/B aimed at fibre shadow rays' measured 4.9 ms of an 18.6 ms moving trace, which may come out slower.
- **Tinted thin glass deepens at a slant** (Easy): Raise thin glass's tint to the power 1/cos θ_t so tinted panes darken at a slant; only 7TEST's car is affected, about 5% darker at 60°. *Done 2026-11-07.*
- **Judge a bounce's roughness by the lobe that took it** (Easy): Take a bounce's roughness from the lobe bsdfSampleCore actually chose, not the material's smoothest lobe, so the live tracer's indirect clamp and lobe mixture act on the paths they were meant for. *Done 2026-11-07.*
- **Filtered texture lookups at the camera hit on moving frames** (Moderate): Filter camera-hit texture lookups on DLSS frames if distant textures crawl; Falcor ships this off, so look for crawl first and try the existing isotropic footprint as a one-line A/B.
- **Smooth reflections spend their own bounce budget** (Moderate): Count mirror-like reflections against their own budget so mirrors and chrome survive a lowered moving bounce cap; nothing to gain at the saved 10 bounces.
- **Nested media as a short priority list** (Moderate, *done 2026-11-10* without priorities; the apartment's wine needs its air gap closed first): A two-slot medium list for liquid in glass, which also fixes the audit's re-entry bug; it does nothing in today's DAZ scenes until solid glass lands.

**Denoiser guides and post**

- **Specular motion vectors, starting with the eyes' catchlights** (Moderate): Give DLSS-RR the motion of reflections: first a fixed cornea hit distance so every figure's catchlight stays put, then a specular motion target for windows and water. *Done 2026-11-07.*
- **Guides that follow the layer that makes the colour** (Easy): Multiply the see-through guide albedo by the glass's tint and the water's absorption, then optionally keep the surface's own guides where its reflection dominates. *Done 2026-11-07.*
- **Bloom, with a star that follows the aperture blades** (Moderate, *done 2026-11-07*, View tab › Image › Bloom and Star): An energy-keeping bloom pyramid (already an open Unreal-review entry) plus a diffraction star matched to our aperture blades, off by default.
- **OptiX's temporal denoiser across exported clips** (Hard): OptiX's temporal model across the frames of an exported clip; turntables fit badly, and the gain is unmeasured and likely small.

**Debug views and tools in the app**

- **Warp occupancy after each reorder** (Easy): Histograms of warp occupancy after each reorder and in the walk and fibre loops; it is the only view into occupancy here, but the levers it would inform have been measured and closed.
- **Shader print at one picked pixel, and frame-wide asserts** (Moderate): Set the unused mouseCoord from a host command so shader printf works headless, then port Falcor's hashed print and frame-wide asserts into a debug variant.

**Testing and measurement**

- **NEE-only and BSDF-only switches, and a test that they agree with MIS** (Moderate, *done 2026-11-08*, they agree within 0.01%): A debug estimator switch (MIS, NEE only, BSDF only) and a render test that the three agree, the only check that can catch a light pdf wrong the same way in every mode.
- **Mitsuba 3 twins of a few test scenes** (Moderate): Emit three render-test scenes as Mitsuba 3 dicts too, for ground truth outside our code: first to settle the skin walk's 0.5-1.5% residual, then rough glass, conductors and the HDR dome.
- **A GPU test fixture in the gtest suite** (Moderate): A gtest fixture that compiles the production Slang headers and runs them on the GPU against their C++ twins, starting from the cloth bench's device setup; later the real texture backend under the residency oracle.
- **Scene B after scene A renders as B alone** (Easy): A render test that opens scene A, then B, and checks B matches B opened fresh within noise, insurance for path tracer state carried between scenes (no such leak is recorded yet).

**Scene, memory and load**

- **Fast-build rebuilds while a mesh is reshaped** (Easy): Build outgrown BLASes of meshes being reshaped for build speed, to shorten the 0.45 s rebuild a big strand hair takes mid-drape. *Measured and rejected 2026-11-08: the rebuild is 16 ms, not 0.45 s, and a fast build saves 0.5-0.9 ms of it.*
- **Identical props share one mesh and BLAS** (Moderate): Props repeated across a scene file build and trace once: the night club's 117 extra copies are two thirds of its prop geometry, about 170 MB of GPU memory.
- **The hit signal measures a slanted surface by its narrow side** (Easy): Count first hits by the ray footprint's minor axis (capped 16:1) so slanted floors and tables stop being the first textures lowered in near-budget scenes.
- **NO_DUPLICATE_ANY_HIT only where any-hit needs it** (Easy): A timing A/B of dropping the no-duplicate-any-hit flag we set on every geometry, then keeping it only on prims whose instances run any-hit, if the static props trace faster. *Measured and rejected 2026-11-08: dropped everywhere, 7TEST and heavyScene traced no faster, the moving view 1-2% slower.*
- **Compact the BLASes that are refitted too** (Moderate, *measured 2026-11-08*: an updatable BLAS compacts to 85-89%, 150 MB on 1TEST; *built 2026-11-09*, `blasCompactDeforming`): Measure how far an updatable BVH compacts; if it pays, posed figures and hair hold compacted, refittable BVHs at rest, and a settled mesh wakes by refit, not a 0.45 s build.
- **Octahedral normals and tangents in the vertex streams** (Moderate, *done 2026-11-08*, 1TEST 320 MB back at no trace cost): Pack vertex normals and tangents octahedrally (28 to 8 B a vertex) with the existing compressUnitVec: about 84 MB, roughly 4%, off the heaviest measured scene.
- **Tangents in the basis normal maps are baked in** (Hard, *measured 2026-11-10 and rejected*: ours are within 0.04 degrees of MikkTSpace's on Genesis 9, under 1 degree over 99% of it): Generate tangents with MikkTSpace-style weighting so baked normal maps decode in their own basis; first measure the angle gap on G9's face, since the size on DAZ content is unknown.

**Haze, volumes, displacement and strands**

- **Haze in the air, lit by the scene's own lights** (Moderate): A thin haze lit by every light in the scene, computed by one estimator at the end of each camera path: beams and halos in the club and casino scenes, off by default.
- **Uneven haze: thicker near the floor, in drifting patches** (Moderate, *done 2026-11-07*, the Light tab's Haze › Height and Patches): A haze density that falls off with height and carries noise, so beams read as volume rather than a grey veil.
- **Hair memory rung: strand segments in one piece** (Moderate, *done 2026-11-08*, the first rung): A memory rung that draws strand segments in one piece instead of two: a quarter to a half of a hair's triangles back, every strand and its centre line kept, at a measured trace cost.
- **The air as its own medium, so haze reaches every bounce** (Hard): A scene-wide air medium kept beside the walk's medium, so haze scatters on every bounce and shows in mirrors and through glass; build it only if the camera-segment haze leaves the still visibly lacking.
- **Displacement as real geometry** (Hard): Displace refined vertices by the map at the item's subdivision, the way Iray does, and keep Falcor's shell tracer for detail finer than the mesh; near nothing in the test scenes.
- **VDB smoke and fog volumes** (Hard): Falcor's bricked NanoVDB grids with local majorants, for authored smoke and fog; pays only with VDB assets, and none are in the library or the scenes.

**Light and path reuse (ReSTIR)**

- **Spatial reuse from the neighbours' records, with pairwise weights** (Moderate): On the moving view, each pixel borrows the lit light samples 3 neighbours found, weighed with Falcor's pairwise MIS. It targets Casino Strip's speckled night walls and is one of the user's conditions for bringing reuse back.
- **Bounce light reused by reconnecting at the second hit** (Hard): Reuse the first bounce's light by reconnecting at the second hit, gated by roughness and distance, so the club's and the apartment's walls boil less on the moving view.
- **Duplication map: shorten the history only where a sample was copied** (Moderate): Cap the reuse history only where a sample has been copied to many pixels: the boiling filter that lets a long history come back, though at today's cap of 1 it has nothing to do.
- **Reuse direct light for the diffuse lobe only** (Moderate): Reuse direct light only through the diffuse lobe and give the glossy lobe a fresh sample each frame, so a lucky record can't leave a lingering highlight on the club's leather.
- **Show every candidate's share, carry one forward** (Moderate): Show both reuse candidates at their MIS weights instead of a coin toss between them, taking the lit-or-black flicker out of the moving view for one more shadow ray a pixel.
- **Full ReSTIR PT: replay smooth bounces, reconnect at the first rough one** (Hardest): Falcor's full ReSTIR PT replays smooth bounces and reconnects at the first rough one, so it can also reuse light in the club floor's reflections, through glass, and on the iris behind the cornea.
- **Reciprocal neighbour pairs: half the shifts for spatial reuse** (Hard): Reciprocal neighbour pairs halve each pixel's shifts in spatial reuse, which may decide whether the unbiased version fits the one-sample moving frame.

---

## Light sampling and emitters

Falcor weighs every emissive triangle by its own texels, builds its light tree over triangles, refits it when lights move, and draws resampling candidates from light tiles made each frame. Our biggest gap is Casino Strip at night. There, emission masks cover whole buildings, so most emissive light samples land on black texels. The first three entries close that gap, but they ship in a different order: the rebuild on texture arrival first, then the mean for cooked maps, then weights per triangle. The rest sharpen the light tree or get ready for light reuse coming back.

### Light weights from each triangle's own texels — Moderate — done 2026-11-06

Done (renderer 471109c, the per-triangle record; 4baebc7, the GPU averaging pass): see improvements.md's Done table. The averages are made on the GPU and read back a few frames after load, so the table is built once more then.

On Casino Strip at night most light samples aimed at a glowing facade hit black texels. Weighing each triangle by its own texels sends them to the lit signs.

- **Falcor:** `Falcor/Scene/Lights/FinalizeIntegration.cs.slang` `finalizeIntegration` gives each emissive triangle its flux from a texture-space raster (`EmissiveIntegrator.3d.slang`). `LightCollection::updateActiveTriangleList` drops zero-flux triangles; `LightCollection.slang` `getTriangleIndex` finds a hit's weight for MIS.
- **Ours:** `src/scene_gpu_tables.cpp` `buildEmissiveTable` gives every triangle its emitter's radiance; the texel is read after the pick (`sampleEmissiveTriangle`), and a BSDF hit's MIS uses one radiance per material (`emitterSelectionRadiance`).
- **Where it pays:** Casino Strip (7TEST): 39 glowing materials, masks over whole buildings, 25-99% black. Samples on black texels, today → per triangle: C_Details 76% → 4%, C_Walls 84% → 14%, H_Details, H_Walls and Mall_Base 96-99% → 0.5% or less, Mall_Adboard 87% → 3.5%, Street_Lamp 90% → 0%; second moment 3-88× lower. Offline estimate on the user's meshes and maps (512 px, 64 points a triangle), in-sample so optimistic; the order holds.
- **Change:**
  - At table build, a compute pass averages 16-64 points per triangle with `SampleLevel` at a LOD fitting its UV area (BC7 included) into `EmissiveTriangle.radiance`, cached per mesh run, material and image.
  - Mix the defensive share per emitter, or black triangles come back.
  - Keep each emitter's triangles in order, zero-flux ones at weight 0; the hit reads `emissiveTriangles[leaf.first + primitiveID]`.
- **Risks:** both MIS sides must agree, tree on and off. A triangle black at a coarse mip but lit at mip 0 gets only BSDF rays.
- **Difficulty:** Moderate — a texture-reading pass at build and a per-triangle lookup on the MIS path.
- **Check:** gtests in `SceneGpuTables.*` and the shader arithmetic (weight 0 never drawn; hit pdf equals sampled pdf). The user looks at Casino Strip at night: facades and street should converge sooner and speckle less while moving. Noise at equal samples on 7TEST: offer.

### Rebuild the light table when an emissive texture lands — Easy — done 2026-11-06

Done (renderer f27bf88): see improvements.md's Done table.

When an emissive texture lands after the light table is built, its emitter's light comes out too bright or too dark, and jumps at the next edit. This keeps both MIS sides on one weight.

- **Falcor:** `Falcor/Scene/Material/Material.cpp` `Material::setTexture` marks a new emissive texture `EmissiveChanged`; `Falcor/Scene/Scene.cpp` `Scene::update` then rebuilds the light collection.
- **Ours:** in `src/scene_residency.cpp` a late texture re-converts its material (`moveSlots`, `m_slotsFollowed`), changing `emissiveLightScale`, but the rebuild condition before `syncEmissive` misses it. NEE keeps the table's `et.radiance`; the BSDF hit's MIS (`emitterSelectionRadiance`) takes the new row, so the weights stop summing to 1. Oracle invariant I6 (`tests/common/residency_oracle.cpp`) would catch it, but no test backend gives an image a mean.
- **Where it pays:** glTF and OBJ imports with PNG or JPEG emissive maps, DAZ under Original textures, and DAZ cold-cache loads while the JPEG stand-in shows. Warm-cache Casino Strip is masked: the BC7 cook's mean is unknown before and after. Plausibly tens of percent, by the pdf ratio: read from code, not seen running. Both texture-weight entries need it.
- **Change:**
  - (a) The hit reads the table's weight, `emissiveTriangles[emissiveGroups[leaf].first].radiance` via `emissiveLeafOf`; mirror it in `emissiveTriangleNeePdf` if RIS returns.
  - (b) `convertMaterial` compares factor × scale before and after; a change on a shown emitter joins the rebuild condition, once a sync.
- **Risks:** (b) adds CPU rebuilds, O(emissive triangles), while textures stream in. With (a) in, a late rebuild costs only variance, so it can be rate-limited.
- **Difficulty:** Easy — one record read on the emitter-hit path and one host flag.
- **Check:** residency gtest, the test backend now giving images a mean: an emissive image lands after the first sync, and I6 holds. Shader-arithmetic gtest: hit pdf equals sampled pdf when row and table differ. The eye can't judge this; a headless check: ask first.

### Light weights for BC7-cooked emissive maps — Easy — done 2026-11-06

Done (renderer bcdb42e) without the KTX2 key: the mean is read from the cooked file's 1 × 1 level, so the existing cache works as it is. See improvements.md's Done table.

Casino Strip's textured emitters are weighed as if their masks were white, so a nearly black wall draws as many light samples as a lit sign its size. The real mean fixes that.

- **Falcor:** `LightCollection::integrateEmissive` (`Falcor/Scene/Lights/LightCollection.cpp`) weighs each emissive triangle by its texels on the GPU (the per-triangle entry); `Falcor/Utils/Image/TextureAnalyzer.h` gives no mean.
- **Ours:** `src/gltf_image_loader.cpp` `imageMeanLuminance` returns -1 for anything but 8-bit RGBA, BGRA, RGB and R; `TextureSlotTable::emissiveLightScale` (`src/gltf_material_cache.hpp`) then uses 1. DAZ emission maps are cooked to BC7 or BC4 KTX2 (`src-tauri/src/texcache.rs`) and Original textures is off, so every Casino emitter falls back. Lowered copies keep their mean (`VulkanGpuBackend::copyImageLevels`).
- **Where it pays:** Casino Strip at night (7TEST). Mask means run from 0.0004 (a traffic light) to 0.31 (a banner). `EMISSIVE_DEFENSIVE_FRACTION` 0.5 pulls each weight halfway to the scene mean, so shares between emitters move by about (m_i + mean)/(m_j + mean): several-fold. Read from code; the noise gain is unmeasured.
- **Change:**
  - The cooker's mip loop ends in the full-resolution linear mean, as a float: write it as a KTX2 key beside `KTXswizzle`; `loadKtx` reads it, and `createFromDecoded` uses it where `imageMeanLuminance` gives -1.
  - Old cache entries: decode the smallest level (`texture2ddecoder`, a Rust dev-dependency today, or a vendored bcdec), or keep 1 until a recook.
- **Risks:** ship it with the rebuild entry, or warm-cache Casino loads mismatch their MIS sides. A decoded 1×1 level is alpha-weighted where there's alpha, and 8-bit after BC7, coarse for a near-black mask: prefer the key.
- **Difficulty:** Easy — host plumbing of one float; no shader change.
- **Check:** gtest: a KTX2 with the key gives that `emissiveLightScale`; a cooked BC7 of a known image matches the RGBA8 path within 1%. Log the scales on 7TEST load. The user compares Casino Strip at night at equal samples.

### The receiver's cosine in the light tree's estimate — Easy — done 2026-11-06

Done (renderer bf01a62): `receiverBoundCosine` in `light_pick.h.slang`, used by both estimates where they cull; see improvements.md's Done table. The noise comparison is not run.

Light samples lean toward the lamps a surface faces, away from those on its horizon: a modest noise cut on streets, walls and floors.

- **Falcor:** `Falcor/Rendering/Lights/LightBVHSampler.slang` `computeImportance` multiplies a node's flux by `boundCosineTerm`, saturate(cos(max(0, θL − θbound))) of the shading normal against the node's bounding sphere, when `upperHemisphere`; on by default (`LightBVHSampler.h`). PBRT-v4's `LightBounds::Importance` does the same.
- **Ours:** `shaders/light_tree.h.slang` `emissiveNodeEstimate` cites PBRT-v4 but leaves that term out: weight / max(d², r²), the emitter's cone, a cull below the plane. `shaders/light_pick.h.slang` `punctualLightPickEstimate` is the irradiance at normal incidence. Both MIS sides call these (`lightPickSet`, `emissiveTreeClimb`, `sizedLightNeePdf`), so a change stays consistent.
- **Where it pays:** Casino Strip's street, which sees facade signs low on its horizon, and walls that see street lamps edge-on; the club's (1TEST) walls under ceiling emitters. Likely tens of percent less variance on diffuse surfaces, not multiples: judgement. Cost: scoring the cut's nodes again was under 1% of a 1TEST still (measured 11-03, improvements.md); this adds a few instructions to each score.
- **Change:** in `emissiveNodeEstimate` with `cull` set, multiply by the bound, θB from the `sin2B` already there; a point inside the bounds stays unjudged. The cull folds in (0 exactly where dot(n, toCenter) ≤ −r). Apply it to every punctual kind (at radius 0 it is exactly max(cosL, 0)). Leave both-sides vertices (volume, diffuse transmission, hair) alone, as Falcor does.
- **Risks:** glossy lobes facing a grazing light get a little less; the 10% `LIGHT_PICK_DEFENSIVE` share covers them. `test_light_pick` expectations built on normal incidence change.
- **Difficulty:** Easy — a local change to two shared Slang/C++ functions with gtests.
- **Check:** gtests `LightTree.*` and `LightPick.*`. Noise at equal samples on 1TEST Camera 3 and 7TEST, means within 0.5%: the number decides, not the eye; ask first.

### Split big emitters into light-tree leaves of their own — Moderate — measured and rejected 2026-11-08

Built and measured, then taken out at the result: see improvements.md's Checked and rejected table. The build was as planned:
- binned SAOH over each emitter wider than 2 m (12 bins, PBRT-v4's cost), run per emitter in parallel;
- a per-triangle slot table (render node and triangleID to table place and leaf) for the BSDF hit's climb;
- unit tests for the split, the slots and walk/climb agreement over a split facade.

7TEST is far bigger than read from code: 117 emitters, 3.36 million emissive triangles. Results from its saved free view (inside the Mercedes, facing the mall's shop fronts and two figures), 1280x827, the user's Render tab, raw 64-sample stills at two seeds:

| Leaf size | Tree nodes | Two-seed noise | Luminance | Table rebuild |
|---|---|---|---|---|
| one leaf per emitter (as is) | about 200 | 0.344 | 0.206 | 276-398 ms |
| 512 triangles | 7,344 | 0.493 | 0.279 | 452-483 ms |
| 2,048 | about 2,000 | 0.539 | 0.297 | 404-440 ms |
| 4,096 | about 1,000 | 0.492 | 0.274 | 298-305 ms |
| 16,384 | 304 | 0.330 | 0.193 | 265-285 ms |

The time a still took and the mean brightness were the same in every run (within 0.03%), so the split was unbiased and cost nothing per sample. The noise rose most on the shop fronts and the pavement at their base, the very points it was meant for. The likely cause is the node estimate (weight over distance squared, with the cone and the bounds' angle): a tight leaf just above or beside a point rates high, though its signs face out and the point sees them edge-on. Whole-emitter leaves, picked inside by power, don't make that mistake. A better per-leaf estimate (the emitter's own cosine at the point, or visibility) is the variant that could change this. The code survives only as a patch in that session's scratchpad (light_tree_split.patch).


A figure at a Casino Strip shop front would draw light from the signs beside it, not from those 40 m up the building.

- **Falcor:** `Falcor/Rendering/Lights/LightBVHBuilder.h` Options build the light BVH over triangles by default: binned SAOH (16 bins, 3 axes, flux-weighted, `evalSAOH`), up to 10 triangles a leaf, with lighting cones.
- **Ours:** `src/scene_gpu_tables.cpp`: one leaf per drawn emitter, `buildTree` splitting at the median of leaf centres, a cut of 64 (`buildLightTree`). In a leaf `selectEmissiveTriangleIn` picks by area × luminance, blind to distance and facing.
- **Where it pays:** Casino Strip, after per-triangle weights. Its emissive building materials span 20-66 m (C_Details 45×45×52 m, Resort 61-67 m, Mall 37 m), so the estimate's max(d², r²) is flat along the street beside them; being one-sided (`figure/materials/lower.cpp`), a facade's normal cone is likely wide, and samples on its far side are wasted. Read from code.
- **Change:** split emitters over about 2 m in radius or 1k lit triangles into sub-leaves of 64-256 triangles by binned SAOH on per-triangle flux, each with its own alias range, bounds and cone. A leaf index per emissive triangle lets `computeEmitterHitMisWeight` climb from the hit triangle's leaf. Small emitters stay whole.
- **Risks:** a deeper walk, about log2(sub-leaves) steps; the first tree paid +10% a sample to reach 1TEST Camera 3's noise 3× sooner (measured, improvements.md), so weigh this the same way. Widest-first may cut poorly among thousands of leaves.
- **Difficulty:** Moderate — a host build heuristic and per-triangle leaf plumbing; the traversal shader stays.
- **Check:** gtests: SAOH picks the cheaper split; `LightTree.*` walk and climb agree with triangle leaves. The user looks at a figure by a lit shop front on Casino Strip: it converges sooner. Noise and time a sample on 7TEST and 1TEST: ask first.

### Refit the light tree when an emitter moves — Moderate

Dragging an environment with the gizmo, or playing a clip with a glowing prop, rebuilds every emissive triangle's record each frame. A refit touches only the moved leaf and the nodes above it.

- **Falcor:** `Falcor/Rendering/Lights/LightBVHRefit.cs.slang` `updateLeafNodes` and `updateInternalNodes` recompute bounds and cones bottom-up and keep the topology (`LightBVH::refit`; `allowRefitting`, on by default).
- **Ours:** `src/scene_residency.cpp`: any transform change of an emitting instance (`emitterMoved`) runs `syncEmissive`, rebuilding and uploading every emissive triangle, the alias tables and the tree, each frame of a drag.
- **Where it pays:** moving a whole environment; DAZ playback or a dial drag with an emissive prop. native.log shows "emissive rebuild" at 0.12 ms for 792 triangles; Casino Strip has hundreds of thousands: read that timer on 7TEST during a drag first.
- **Change:** on a rigid move, records need nothing: `EmissiveTriangle` holds no world-space data, and each emitter's alias table survives uniform scale. Recompute the moved leaf's centre, radius and axis from cached object-space bounds and cone, refit its ancestors to the cut, update the leaf weight, `emissiveTotalWeight` and `emissiveMeanLum`, and upload only the group table (64 B a node).
- **Risks:** non-uniform scale changes areas, so rebuild. The tree degrades as emitters drift; rebuild once the pose settles, as vertex writes already do. Oracle invariant I6 (`tests/common/residency_oracle.cpp`) compares the table byte for byte with a fresh build and needs a refit-aware check. Baked world-space records (the self-contained records entry) undo the cheap path.
- **Difficulty:** Moderate — an incremental update of a tree only ever built whole, and an oracle that must learn it; no shader change.
- **Check:** gtest: a refit after a rigid move gives a fresh build's bounds and cones on the same topology. The "emissive rebuild" timer on 7TEST with a moving emitter: a narrow timing the eye can't judge.

### Self-contained emissive triangle records — Moderate

Each emissive light sample would load one record instead of chasing the render node, the index buffer and three vertices. Its share of the frame is unknown, so measure before building.

- **Falcor:** `Falcor/Scene/Lights/LightCollectionShared.slang` `PackedEmissiveTriangle`, 64 B: world positions in fp32 with fp16 UVs packed alongside, an octahedral normal, area, material and light index. `LightCollection::updateTrianglePositions` (`UpdateTriangleVertices.cs.slang`) refreshes moved instances on the GPU.
- **Ours:** `shaders/gltf_scene_io.h.slang` `EmissiveTriangle` is a 36 B reference. `sampleEmissiveTriangle` (`shaders/pathtrace_functions.h.slang`) reads the render node's matrix, the prim, the index buffer and three positions, then the UVs again in `sampleShadowTexture` and `getOpacity`. `buildEmissiveTable` computes the world vertices and drops them.
- **Where it pays:** every vertex that picks an emitter and every RIS candidate; Casino Strip and the club pick emitters at most vertices. The light tree's cost on 1TEST Camera 3 (92 ms a frame with it, 77 without; measured 10-30, docs/pathtracer-perf-audit.md) sat in the rays it sends, not its arithmetic, so this load chain's share is likely small.
- **Change:** add world v0, e1, e2 and three fp16 UVs, written by `buildEmissiveTable` from the vertices it already transforms. Keep the live path for skinned emitters marked stale.
- **Risks:** a deforming emitter would be sampled off its live surface (bias, light leaks) unless it keeps the live path or gets a GPU refresh. Records about 2× larger, offset by culling zero-flux triangles. A rigid move then rewrites records, undoing the refit entry's cheap path. The opacity texel read stays.
- **Difficulty:** Moderate — a record layout change on the every-frame sampling path, plus a staleness rule.
- **Check:** unit test: a record's world triangle matches the live transform. A frame-time A/B of 7TEST and 1TEST stills on an idle GPU, best of rounds, with `tests/render/emitter_cutout.py` unchanged: ask first.

### A cheap RIS target, the full material only for the kept sample — Moderate

If light reuse comes back, each candidate would be weighed by a two-lobe stand-in for the material, not our full layered one: one of the two costs that sank extra candidates on 11-05.

- **Falcor:** `Falcor/Rendering/RTXDI/RTXDIApplicationBridge.slangh` `RAB_GetLightSampleTargetPdfForSurface`: Lambert plus GGX D·G with Fresnel over specular, mixed by the diffuse probability, times scalar Li, from a 16 B surface record (`SurfaceData.slang`). Any positive target keeps RIS unbiased; this one covers the upper hemisphere only.
- **Ours:** the RIS loop in `shaders/gltf_pathtrace.slang` (compiled out, `USE_LIGHT_RIS` 0) runs `evaluateSurfaceForLight` for every candidate; reuse adds two more full evaluations a record (`lightReuseMis`, `lightReuseMaterialThere`). improvements.md's ReSTIR entry lists "weigh by a cheap BSDF" as a next step.
- **Where it pays:** only with RIS or reuse back. Measured 11-05 on 7TEST: 4 candidates +115% frame time, 8 +195% (improvements.md); the split between light and material is unmeasured. Most on skin's walk-entry lobes, hair and layered cloth, where 16-32 full evaluations at the first hit would erase the gain.
- **Change:** pack diffuse albedo, specular F0, roughness and a transmission flag once a vertex; weigh candidates by Lambert + GGX, with a back-hemisphere Lambert for both-sides materials; shade the kept one with `evaluateSurfaceForLight`.
- **Risks:** the stand-in must be nonzero wherever the material is: transmission, hair fibres and volume entry need a far-side lobe, or a light behind a sheer or a backlit leaf is never kept (bias). A poor fit on hair or sheen only adds variance.
- **Difficulty:** Moderate — per-vertex packing and new numerics in the RIS path, with care over support.
- **Check:** gtest: RIS with the stand-in stays unbiased against the full target on transmission and hair-like models (extend `LightRis.*`). Time a candidate and error at equal time on 7TEST and 1TEST: ask first.

### Pre-drawn light tiles as cheap candidates — Hard

The "many cheap candidates" improvements.md asks for before light reuse returns. Alone it repeats the 11-05 loss.

- **Falcor:** `Modules/LightTileResampling/GenerateLightTiles.cs.slang` fills 128 tiles of 1024 resolved light samples each frame from the power alias tables. `RenderPasses/PathTracer/LightTileRISHelper.slang` `LightTileRIS::GenerateSample`: each 8×8 screen tile reads one light tile at a stride, max(1, 32/vertexIndex²) candidates, still evaluating the material for each. The BSDF hit's MIS uses `emissiveSampler.evalPdf`, the same table.
- **Ours:** `shaders/light_ris.h.slang`, compiled out: each candidate is a full `sampleLights`, re-scoring every punctual light and the 64 cut nodes (`lightPickSet`). Measured 11-05 on 7TEST: 4 candidates +115% for 7% less error, 8 +195% for 10% less; reuse took the moving frame 30 → 40 ms, and leather and bark sparkled under DLSS-RR.
- **Where it pays:** Casino Strip at night (84% direct light, speckled walls). 16-32 candidates for the cost of 1-2 today is a hope: repeated pick scoring was under 1% of a 1TEST still (measured 11-03), and the material evaluation stays.
- **Change:**
  1. Measure how a candidate's cost splits between `sampleLights` and `evaluateSurfaceForLight`; hoist `lightPickSet` out of the loop.
  2. A per-frame pass fills tiles of 32 B samples from our power tables, after per-triangle weights; the tree's sample stays candidate 0, the two sources mixed by the balance heuristic.
  3. Spatial reuse and a boiling filter.
- **Risks:** a tile candidate still needs the tree's pdf for its MIS weight. A power pool fills with the 8.8M cd/m² lamps and misses near, dim ones. Shared tiles blotch under RR. Shadows stay out of the weights.
- **Difficulty:** Hard — a new per-frame pass, mixed-pdf RIS, and DLSS-RR on the every-frame path.
- **Check:** gtest: mixed-source RIS stays unbiased (extend `LightRis.PointAndAreaCandidatesMix`). Error at equal time on 7TEST and 1TEST, and held-still flicker on the club's leather and 7TEST's palm bark: ask first.

## Materials and BSDFs

Falcor's material code is a standard BSDF plus some research pieces: lobe picks weighted by what each lobe returns, a fitted sheen albedo, the spherical-cap VNDF, a stochastic layered BSDF, and a viewer and an optimizer that work on BSDF slices. Two of the ideas fix things we already know are off: dark glossy surfaces waste their samples, and the sheen has an open bug, M47. The rest are references and tools that tell us whether our hand-set numbers are right. None of the gains here is measured in our renderer; the skin numbers come from the 11-02 energy audit.

### Pick lobes by what they carry — Easy — done 2026-11-06

Done (nvpro_core2 d5807ff, renderer 1f3bf05): see improvements.md's Done table. The floor is a tenth of the weight before renormalizing, so a black base is still picked about 9% as often as it weighs.

Dark glossy surfaces stop wasting reflection samples on a near-black base: less boil while you move, a still that clears sooner, the same converged image.

- **Falcor:** `Falcor/Rendering/Materials/BSDFs/StandardBSDF.slang` `StandardBSDF.__init` picks a lobe by its weight times the luminance it returns; `sample` reports the mixture pdf of those picks.
- **Ours:** `nvshaders/bsdf_functions.h.slang` `computeLobeWeights`' layer weights (albedo-based since the Unreal review) are the energy shares and also the pick (`lobeFromWeights`, `findLobe`); the diffuse share ignores the base colour. A 0.04 base under a 0.05 specular sends 95% of its BSDF samples to a lobe returning 4% of their light.
- **Where it pays:** black leather, latex, vinyl, dark coated props. The Latex, Glossy and Leather looks (`src/lib/materialLooks.ts`) coat any colour; on a dark garment the coat gets about 5% of the samples (read from code). Likely the dark polished floors of the 7TEST casino at night and the 1TEST club (judgement). In the 0.04 example the glossy share goes from 5% to about 57% (offline estimate).
- **Change:**
  - Keep the layer weights s_j; the pick gets its own array, P_j ∝ s_j·a_j, floored at 10% of s_j (M47's separate pick).
  - a_j from our layering, not Falcor's unlayered sum: 1 for specular, coat and specular2 (`bsdfLobeFresnel` divides them by their albedo); lum(baseColor·`bsdfUnderCoat`) for the metal; lum(tint) for the diffuse; 1 for the scatter walk.
  - Sample from P, scale by s_j/P_j; the mixture pdf becomes Σ P_j·p_j. `bsdfEvaluateCore`, used past a rough bounce by default, scales too.
- **Risks:** both MIS sides must read the same P, or light moves between lobes.
- **Difficulty:** Easy — a few lines in four functions; the tests catch a pdf mismatch.
- **Check:** `BsdfLobes.SamplesFollowTheReportedPdf`, `TheMixtureSampleReportsTheEveryLobePdf` and `EveryLobeIsTheMeanOfOneRandomLobe` on a dark glossy fixture; a test that a 0.04 base picks its specular at least 40% of the time. The eye can't judge variance: offer RMSE at 4 and 16 samples on a black glossy plane under an HDR dome.

### Sheen that takes from the base only what it reflects — Easy — done 2026-11-06

Done (nvpro_core2 d5807ff, renderer 1f3bf05), closing M47: see improvements.md's Done table. The table is 32 x 32 by square roots of roughness and N.V; a linear 16-row one was 0.03-0.15 off at low roughness.

A velvet or satin sheen adds its pale rim without greying the fabric under it, and a faint sheen stops dimming the garment's colour. It closes the open bug M47.

- **Falcor:** `Falcor/Rendering/Materials/BSDFs/SheenBSDF.slang` `SheenBSDF.evalAlbedo`: the sheen's directional albedo by Estevez and Kulla's fit; what the sheen doesn't reflect goes to the layer below.
- **Ours:** `nvshaders/bsdf_functions.h.slang` `computeLobeWeights` charges the base `pow(1 − |VdotN|, sheenRoughness)` over itself plus 0.5, its colour term commented out: nothing head-on, 59% of the base at 60° and roughness 0.5, for a sheen colour of 0.05 or 1. `BsdfLobes.ALayerOverAWhiteBaseAddsNoEnergy` checks only the ceiling. M47 (`docs/vertical-inspection-2026-10-30.md`): a near-black sheen leaves about 48% of the base; at white or Velvet the rim is too strong.
- **Where it pays:** the Clothes tab's sheen, the Velvet look (`#cccccc`, roughness 0.35, `src/lib/materialLooks.ts`), glTF props with KHR_materials_sheen. The DAZ lowering writes no sheen, so a figure's clothes change only where someone added one (read from code, not seen running).
- **Change:**
  - Bake E(NoV, roughness) for our own v-cavity lobe, 16×16, from `brdf_sheen_eval` compiled as C++, as `utils/ggx_albedo_table.py` bakes the GGX table.
  - Weight = max(sheenColor) · E, KHR's albedo scaling; divide the lobe's value by the same, as `bsdfLobeFresnel` does for GGX.
  - Falcor's fit is for other masking. Should ours switch, `nvshaders/pbr_ibl_eval.h.slang` `composeIBLAnalyticKhronos` has the KHR formula and `nvshaders/hdr_charlie_brdf_lut.slang` a baker, unused since the raster went.
- **Risks:** saved sheen edits change look; one table lookup per sheen hit.
- **Difficulty:** Easy — one baked table and two lines; Moderate together with the separate pick.
- **Check:** a furnace floor test: white sheen over white returns 1 ± 0.01 at every NoV, and a sheen colour of 0.05 moves the base by under 5%. Look: Velvet on a dark garment, its rim softer and its colour kept toward the edges; a coloured fabric under a faint Clothes-tab sheen, no longer dimmed.

### Skin that comes back at its colour map, face-on — Moderate — done 2026-11-06

Done behind the Render tab's *Skin at its map* (renderer 67c4f45, off by default); see improvements.md's Done table. No renders were needed in the loop. With the diffuse exit, what the slab returns face-on is the escape probability of a walk entered head-on in an isotropic half-space: 1 − H(1)·√(1 − α), Chandrasekhar's H-function, which a Monte Carlo walk matches to 0.0002. The inversion is that, fitted in Chiang, Kutz and Burley's form (`shaders/skin_albedo.h.slang`). The H-function also confirmed the other fit targets the direction average: within 0.5% for a pale skin, 2.4% at a dark map. Rendered, the refraction entry now returns 0.990, 0.992, 0.984 of A (before 0.943, 0.879, 0.848). The cost is at a slant: at 60° a pale skin reads 3–8% above its map, and under one frontal light the exit Fresnel puts it 5% above in every channel.

Front-lit skin would read as its colour map, as the shader intends, instead of 6–15% darker, most in blue.

- **Falcor:** `RenderPasses/BSDFOptimizer/BSDFOptimizer.cs.slang` fits material parameters by autodiff (`computeLoss`, `bwd_diff`), not a subsurface albedo. What carries over is fitting against the forward model: here our own walk, without derivatives.
- **Ours:** `shaders/gltf_material_eval.h.slang` `multiToSingleScatterAlbedo` inverts the base colour, read as multiple-scattering albedo A, by Chiang, Kutz and Burley's fit, "so lit from the front the surface is its colour map". The fit targets the hemispherical albedo, which the diffuse entry hits. The app's refraction entry returns 0.944, 0.880, 0.850 of A face-on (measured, the 11-02 energy audit), as Chandrasekhar's H-function predicts. `tests/render/skin_furnace.py` asserts only the diffuse entry.
- **Where it pays:** every figure's skin, if a photo-sourced map means the colour skin shows. For scale, the diffuse entry, which hits A, made Mirel's face 5–9% brighter in the still (measured, `docs/improvements.md`); the user preferred the refraction entry's look.
- **Change:** offline, bisect the single-scattering albedo for about 32 values of A per channel with `skin_furnace.py`'s slab as the function (monotone, about 6 renders a point at 128×128, 1024 samples). The slab must match the app: refraction entry, `ptVolumeDiffuseExit` on, and the skin's specular layer, which it lacks today. A 1D table beside the fit, behind a switch.
- **Risks:** it decides what the map means; today's darkening is right for the hemispherical reading. One table matches face-on or the hemispherical mean, not both.
- **Difficulty:** Moderate — a table built with renders in the loop, and a decision about the map.
- **Check:** ask first (GPU minutes): the build, and `skin_furnace.py` asserting the refraction entry within 1–2% of A. Then a look on 10TEST and faceTest, switch on against off: does front-lit skin read as its map, or too pale?

### Bounded VNDF sampling on the spherical-cap sampler — Easy — done 2026-11-07

Done as both steps at once (nvpro_core2 `hvd_ggx_sample_vndf_bounded`, `ggx_vndf_reflection_g1`), the anisotropic lobes included with the smaller alpha, which stays exact. Rougher lobes gain most and at every view, not only grazing ones: at alpha 1 none of the samples is lost where 9-41% were, the lobe's variance ×0.18-0.35; at alpha 0.3 ×0.53-0.65 (`utils/bounded_vndf.py`). Whole frames at 256 samples: the helmet -6%, the chair -8%, the others within the noise. The renderer's RENDERING_ARCHITECTURE.md, Reflection sampling.

Fewer reflection samples lost below the surface at grazing views, which a figure has along every silhouette, so rough metal and leather are a little less noisy. Already on the Unreal list; Falcor adds the sampler the bound is written on.

- **Falcor:** `Falcor/Rendering/Materials/IsotropicGGX.slang` `SampleVndf_Hemisphere`, `sampleGGX_VNDF`: Dupuy and Benyoub 2023's spherical-cap VNDF, no tangent frame, no branch at normal incidence. Isotropic only; `AnisotropicGGX.slang` keeps the older form. No bounded version.
- **Ours:** `nvshaders/pbr_ggx_microfacet.h.slang` `hvd_ggx_sample_vndf` is Heitz 2018, anisotropic. `brdf_ggx_smith_sample` absorbs a sample reflected below the surface. `docs/unreal-ideas.md` "Also worth doing" lists bounded VNDF sampling (S); not built.
- **Where it pays:** reflection lobes at alpha 0.3 and up (rough jewellery and armour, leather, skin's broad lobe, Iray glossy layers at 0.5–0.7), through environment and emitter MIS and indirect glossy light. Variance only, unmeasured.
- **Change:**
  - Step 1: the cap sampler in place of `hvd_ggx_sample_vndf`. Same distribution and pdf, a few ALU saved, nothing else; the bound is a few lines on top.
  - Step 2, all of the payoff: Eto and Tokuyoshi 2023's bound for the reflection lobes (specular, metal and so the flakes, coat, specular2), its pdf in `brdf_ggx_smith_eval` and `brdf_ggx_smith_sample`. Transmission stays unbounded, as do anisotropic rows unless the paper's anisotropic bound goes in.
- **Risks:** the bounded pdf must match on both MIS sides. The bound is conservative: it cuts the samples lost below the horizon, not to zero.
- **Difficulty:** Easy — a sampler and its pdf, with chi-square and pdf tests in place.
- **Check:** `BsdfLobes.SamplesFollowTheReportedPdf` and the chi-square tests at alpha 0.1–1 and NoV 0.05–1; a test that the bound loses fewer samples below the horizon than the unbounded sampler. Offer RMSE at equal samples on a rough metal sphere under an HDR dome.

### A ground truth for the coat's darkening — Moderate — done 2026-11-09

Done as three tests, which print the table when they run: `BsdfLobes.TheCoatReferenceKeepsEnergyAndIsTheSmoothCoatsClosedForm`, `ACoatDarkensADiffuseBaseAsTheLayersStackedExactly` and `ACoatOverASpecularBaseAgainstTheExactStack` (the renderer's `tests/test_bsdf_lobes.cpp`, `coatedReference`). The walk is our own, written from the paper, not Falcor's code. It is an exact rough dielectric of index 1.5 (visible-normal sampling, exact Fresnel, Smith masking) over the uncoated material, with nothing between.

- **Checks on the walk:** under a smooth coat it keeps all of white's light. It matches the smooth coat's closed form, F + T·E(1 − K)/(1 − E·K) with K = 1 − (1 − F_avg)/n² = 0.596, within 0.003.
- **Limit:** a rough coat loses light to the walk's single scattering (0.82-0.86 of white at roughness 0.4), so the tables stop at 0.2. DAZ's Top Coat Roughness defaults to 0.1.
- **The darkening is physics.** A smooth coat over a diffuse base gives back 0.49 of a 0.3 base (the hand check below said 0.47); ours gives 0.53. Over the grid ours is 0-7.5% brighter than the exact stack, most head-on. K already is the diffuse 0.596. The gap is E, which counts a 9% base specular that a Lambert base doesn't have. K stays.
- **The larger gap is a base with its own reflection** (a plastic's specular, a metal). The coat bends the light in, so the base sees the view within 42° of its normal: its Fresnel never rises toward grazing, and what it sends past 42° stays inside by total internal reflection. Ours keeps the base's own rise under the coat's.
  - From a view cosine of 0.4 to grazing, a coated dark plastic is up to 37% too bright and a smooth metal 33%; on a light metal at grazing that is +0.17 of albedo.
  - A rough metal is up to 22% too bright at every view.
  - Head-on, a smooth metal comes out up to 11% too dark. A plastic's own specular isn't darkened at all, so it is 8-15% too bright.
  - The fix is open in [improvements.md](improvements.md) ("A coat over a base with its own reflection").
- No image changed. The tests' bounds hold today's gaps, so closing a gap tightens them.

Tells whether a top coat darkens the colour under it by physics or by our heuristic, and lets the one number behind it be fitted. It changes no image by itself.

- **Falcor:** `Falcor/Rendering/Materials/LayeredBSDF.slang`: Guo et al. 2018's position-free walk between a top and a bottom interface (optional medium, up to 64 bounces). The coated diffuse and coated conductor in `Falcor/Rendering/Materials/PBRT/` use it.
- **Ours:** `nvshaders/bsdf_functions.h.slang` `bsdfCoatDarkening` is OpenPBR 1.1's (1 − K) / (1 − E·K) with a heuristic K. The tests pin the formula's own numbers (`BsdfLobes.ACoatDarkensADarkBaseAndLeavesWhite`: 0.53 of a 0.3 base) and ceilings, not a ground truth.
- **Where it pays:** 1,200 Iray surfaces in the library have a coloured top coat, plus PBRSkin's coat and lip gloss. `docs/material-model-plan.md` names the darkening as the one look that may read wrong: about 25% on a mid colour at DAZ's common weight of 0.5. A hand check of a smooth coat over Lambert 0.3 gives about 0.47 of the base against our 0.53 (offline estimate), so the oracle would likely confirm the order and maybe tune K.
- **Change:** port the walk, about 150 lines, into `tests/test_bsdf_lobes.cpp`: our GGX dielectric on top, Lambert or our metal below, no medium. Compare the mixture's directional albedo (`carriedAt`) over a small grid of base colour, coat roughness, base roughness and NoV. Print the error table; assert a tolerance today's model passes.
- **Risks:** a few million walks: keep the grid small or mark the test slow. The reference is a model too (Smith interfaces, no wave optics).
- **Difficulty:** Moderate — new numerics, in the tests only.
- **Check:** the test is the check, its output the error table. If K moves, a look at the plan's coat items (Boho Shorts Outfit, Lingerie Robe Set, Throne Defender Armor): how dark each coated colour reads.

### Metals with an edge tint — Moderate — done 2026-11-07

Done: Material tab › Surface (a prop's or a garment's) › Metal or Brushed, then one of eight named metals (gold, silver, copper, brass, aluminium, chrome, iron, titanium), protocol 42, `FV_materials_edge_tint` (the renderer's developer.md). The F82 tint rather than (n, k) through the exact conductor: it is OpenPBR's, the record `docs/material-model-plan.md` targets, it keeps a colour map as the metal's head-on colour where (n, k) would replace it, and white is Schlick's bit for bit. Each metal's tint is fitted to its measured (n, k) over the visible spectrum (the renderer's `utils/metal_edge_tints.py`): the F82 curve is within 0.03 of the measured metal at every angle. Measured, the gain is larger than guessed below for the dark metals and smaller for gold: Schlick's is up to 0.18-0.20 too bright toward grazing on chrome, iron and titanium and 0.11 on aluminium, but only 0.02-0.05 on gold, copper and brass, and gold's hue shift at the rim is about 0.01. The multiple scattering gives back by the tint's share of the Fresnel's average. A named metal also gives a surface its colour where the colour is neither edited nor a map's.

Gold and copper get the slight colour shift and dip in reflectance toward their edges that real metals have. Small by eye except on large polished metal.

- **Falcor:** `Falcor/Rendering/Materials/Fresnel.slang` `evalFresnelConductor(eta, k, cosThetaI)`, per channel, used only by `Falcor/Rendering/Materials/PBRT/PBRTConductorMaterialInstance.slang`, a pbrt-import material with authored eta and k. `StandardBSDF`'s metals are Schlick from the base colour, like ours: Falcor shows the formula, not how to drive it from base-colour content.
- **Ours:** the metal lobe, flakes included, is Schlick from the base colour (`nvshaders/bsdf_functions.h.slang` `bsdfLobeFresnel`) with Turquin's multiple-scattering factor (`ggxMultiScatterFactor`). `nvshaders/pbr_ggx_microfacet.h.slang` `fresnel_conductor` exists, used only by thin film. `docs/material-model-plan.md` lists F82 edge tint among what OpenPBR has and we lack.
- **Where it pays:** gold and silver jewellery, armour, chrome on props and the casino's cars, metallic flakes. A few percent of reflectance at 60–85° and a hue shift at the rim of gold and copper (judgement, not measured).
- **Change:** DAZ authors no edge tint or complex index, and the plan's rule is that a field must visibly change something, so drive it from a preset: the Metal and Brushed looks (`src/lib/materialLooks.ts`) choose a named metal. Either:
  - an F82 tint (OpenPBR's correction to Schlick) with an optional edge colour defaulting to today's look, or
  - measured (n, k) per named metal through the exact conductor, with `ggxMultiScatterFactor` from that Fresnel's hemispherical average.
- **Risks:** the default must stay Schlick, or the library's metals shift. New UI. A little more math per metal sample.
- **Difficulty:** Moderate — a new parameter through the material, the row and the lobe; the Fresnel code exists.
- **Check:** unit tests: the exact conductor matches pbrt's at a few angles; a rough gold stays at or under 1 in the furnace. Look: a gold necklace with the gold preset, its edges' colour against its centre.

### Fit old-shader highlights instead of matching them by eye — Moderate

Older 3Delight-era props and environments would shine as their authors set them, from a fitted table rather than a mapping matched by eye.

- **Falcor:** `RenderPasses/BSDFOptimizer/BSDFOptimizer.cs.slang` descends 0.5·(f − f_ref)² over a BSDF slice with Slang autodiff, stepped by Adam in `BSDFOptimizer.cpp`. `Falcor/Rendering/Materials/MERLMaterialInstance.slang` keeps a fitted DiffuseSpecular proxy with its loss.
- **Ours:** `figure/dson/legacy_materials.cpp` `legacyRoughness` maps DAZ Default and UberSurface glossiness to roughness by hand. DAZ Default's curve, 1 − (g − 0.47) · 0.7 / 0.53, was matched by eye against UberSurface ("50% looks like UberSurface's 4%"). The thin preview's diffuse (`diffuseSoftening`) and the coat's K are hand-set too. `closure_probe` evaluates our side on the CPU; nothing fits.
- **Where it pays:** 1,497 DAZ Default, 614 UberSurface and 31 AoA surfaces, about 2,140 of the library's (`docs/material-model-plan.md`, the M1 sweep). The 366 unclassified are strand hair, transition and hairline surfaces, not Blinn or Phong highlights. The gain is fidelity to the author's intent under 3Delight, not to physics (judgement). The same harness could fit K against the coat oracle.
- **Change:** offline Python (numpy and scipy, Nelder-Mead or L-BFGS on finite differences), no autodiff:
  - our side from the BSDF viewer's slice dump;
  - the reference a closed form re-derived from DAZ's documentation of its Default highlight;
  - the table into `legacy_materials.cpp`, with a test pinning a few entries.
- **Risks:** the fit is only as good as the reference; DAZ's shaders may not be copied, only their formulas re-derived. Slices ignore textures. A refit changes old content's look.
- **Difficulty:** Moderate — an offline optimizer and a reference to source; no shader change.
- **Check:** the residual per entry, and a unit test pinning the table. Look: an UberSurface prop before and after, its highlight's size and strength.

### A BSDF viewer on the CPU: lobe slices and a furnace ball — Easy — done 2026-11-11

Built as fv_parity's `slice` step and `pnpm library:slice` (`figure/tools/material_views`,
`probeViews` in closure_probe): a lit ball, a furnace ball, the summed slice and a slice per lobe,
each lobe through `bsdfEvaluateSumWeighted` with the others' weights 0 so they add to the sum. A
glTF material draws in ~0.3 s, a library file's surfaces after its load. Measured skin draws as its
interface only (the walk's medium isn't a lobe). Hair fibres aren't drawn.

Each material change gets a picture in seconds, a lobe's shape and a ball under white light, with no app and no render: before-and-after PNGs for the user, and something an agent can look at too.

- **Falcor:** `RenderPasses/BSDFViewer/BSDFViewer.cs.slang` and `BSDFViewerParams.slang`: `BSDFViewerMode::Slice` and `::Material`, per-lobe `AlbedoSelection`, `enableDiffuse` and `enableSpecular`, `usePdf`, a directional light, an environment map or a furnace, `applyNdotL`.
- **Ours:** `figure/tools/closure_probe.cpp` compiles `evaluateMaterial` and the BSDF as C++ and reports each lobe's weight and albedo at four view cosines (`ClosureAt`). It is linked into `fv_parity` and the test exe, not a command of its own. Nothing draws a lobe.
- **Where it pays:** the other entries here: a DAZ Uber surface's two lobes under its coat as a slice, the Velvet look on a ball. Fibre hair too: `shaders/hair_bsdf.h.slang` already compiles as C++ in `tests/test_hair_bsdf.cpp`, and hair is where a lobe's shape is hardest to judge from numbers. Tooling; it changes no image.
- **Change:** an `fv_parity` step, `slice <material>`, writing EXR and PNG from `bsdfEvaluateAll` on the CPU with the probe's neutral textures:
  - a 256×256 θ_h × θ_d slice per lobe and summed (BSDFViewer's layout);
  - a 256-pixel ball under a white furnace, and one under a directional light.
  - Build it with the first material change that needs pictures.
- **Risks:** CPU only, neutral textures, no normal maps: it doesn't replace a look in the app. Keep it a tool, not a test.
- **Difficulty:** Easy — a loop over directions around code that already compiles as C++.
- **Check:** unit test: a Lambert lobe's slice is flat and a GGX lobe's peaks at θ_h = 0. Then the PNGs.

## Path tracer core and glass

Eleven ideas from Falcor's path tracer and its glass code. All eleven survived the second reading, most with corrections. The cheapest are three fixes to which samples each bounce takes and how they are weighted: keep a bounce on its lobe's side of the face, skip the shadow ray at perfectly smooth glass, and sample lights through frosted thin glass. The biggest visible change is reading DAZ's Thin Walled, so solid bottles and glasses refract and thin panes reflect from both faces. Falcor's own glass BSDFs for those (DielectricPlateBSDF, BeerBTDF) are dead code in 9.0, so take their formulas, not their code.

### Solid bottles and glasses refract: honour Iray Uber's Thin Walled — Moderate — done 2026-11-06

Done (renderer 2908b35), behind the Render tab's Solid glass switch, off by default until compared: see improvements.md's Done table. Liquids in their glass: nested media, done 2026-11-10 (below).

The club's bar bottles and glasses, and the apartment's wine glass and oil bottles, would bend what is behind them and show glass's bright rims. Today they read as flat cellophane, where Iray refracts them.

- **Falcor:** `plugins/importers/MitsubaImporter/MitsubaImporter.cpp` `buildBSDF`: `dielectric` is a closed refracting solid, `thindielectric` a thin surface; the PBRT importer alike.
- **Ours:** `figure/dson/materials.cpp` never reads Thin Walled for refraction, and `figure/materials/lower.cpp` gives every refractive surface `Volume{}` with thickness 0, so light goes straight through. Closed media already work for glTF's `KHR_materials_volume`: culling is off for thickness > 0 (`src/scene_material_bits.hpp`) and `dlssTraceClearGlass` refracts through them.
- **Where it pays:** counted from the .duf files, not seen running: in 1TEST's club, 53 of 93 refractive materials have Thin Walled off (19 wax candles, 19 bottles, 12 glasses, 3 racks); heavyScene's apartment 5 of 11 (2 glasses, 2 oil bottles, the wine). 7TEST's car is all thin; Santorini and the casino have none.
- **Change:** read Thin Walled for Iray Uber refraction; off lowers to `Volume{.thickness = 1}`, with attenuation from Transmitted Color and Distance only where authored. Keep the tint per crossing, or a bottle darkens across its diameter. Eye shells keep their own rule. Behind a lowering option first.
- **Risks:** the wine touches its glass, and one `isInside` flag gives that face the wrong IOR ratio. Open shells and doubled faces in DAZ props. Still no caustics: shadow rays pass straight through. The candles turn clear absorbing solids, maybe glassier than Iray's.
- **Difficulty:** Moderate — the lowering is one flag; closed meshes and liquids in glass are the work.
- **Check:** unit tests in `tests/figure/test_materials.cpp` (Thin Walled off lowers to thickness > 0, on to 0, eye shells unchanged). The user compares 1TEST's bar and the apartment's wine glass with the option on and off.

### A bounce leaves on the side its lobe says — Easy — done 2026-11-06

Done (nvpro_core2 38355ef, renderer 4fb8ebc): see improvements.md's Done table. Built in the BSDF rather than after `bsdfSampleCore`, so the pdf both MIS sides read leaves the dropped directions out and the existing pdf tests check it. The leak figures below were wrong: a cosine lobe tilted by t leaks (1 - cos t) / 2, measured 9.0% at 35 degrees.

Bounce light stops leaking through thin cloth and lash sheets, and into bodies, where a normal or detail map tilts the shading normal past the face.

- **Falcor:** `Falcor/Scene/Material/ShadingUtils.slang` `isValidHemisphereReflection` and `isValidHemisphereTransmission`: a reflection must leave on the view's side of the face normal and a transmission on the far side, or eval, sample and pdf give 0. `RenderPasses/PathTracer/PathTracer.slang` `generateScatterRay` offsets the next ray by lobe type.
- **Ours:** `nvshaders/bsdf_functions.h.slang` tests directions only against the shading normal (`bsdfSpecularFrame` guards mirror directions only). `pathTraceOneBounce` (`shaders/gltf_pathtrace.slang`) picks `offsetDir` from the direction's sign against `hit.geonrm`, so a reflection that dips below the face starts behind it.
- **Where it pays:** skin's detail layer and micro-relief, lash sheets, caps, brows, cloth weave, environment normal maps, and skin-walk exits (a sample below the outer face re-enters the body). The leaking share of diffuse samples is (1 − cos θ)/2 for a tilt θ, 3% at 20° and 15% at 45° (measured 9.0% at 35°; the first estimate, (θ − sinθcosθ)/π, was wrong); it shows at grazing views and silhouettes. Hair cards are fibres and gain nothing.
- **Change:**
  - After `bsdfSampleCore`, except fibres, the ground plane and water: absorb when the side of `hit.geonrm` disagrees with the event, and pick `offsetDir` from the event.
  - Light samples below the face but above the shading normal get MIS weight 1: the BSDF can't reach them, and the terminator offset reaches them on purpose.
- **Risks:** a little darker where bumps are strong and views graze: the leak's energy. Backlit sheer cloth glows less. Restarting from `hit.shadowPos` instead re-hits a flat triangle: an experiment, not Falcor's way.
- **Difficulty:** Easy — a dot product, a side choice and one MIS weight.
- **Check:** a unit test of the classification helper. The user looks at backlit thin cloth and 10TEST's jaw and cheek silhouettes for less glow-through. Counting the rejected share headless: ask first.

### No shadow ray at clear glass, tear films and smooth metal — Easy — done 2026-11-07

Done (renderer cde8397); see improvements.md's Done table. Measured: a still's sample 2.1% cheaper at 1TEST's bar, 0.6% in its saved view; the eye close-up's gain, guessed larger, is under the noise (the eyes are a few per cent of the frame). The gate is tighter than below: `CLEAR_CROSSING_ALPHA` became `CLEAR_CROSSING_ROUGHNESS` (alpha 0.01), and a lobe that wide still finds the sun or a bulb better through its light sample, so it is GGX alpha 5e-4 (`SMOOTH_VERTEX_ALPHA`), just above the tear film's cap. Its tests found that a lobe whose view is behind a bump reflects below its shading normal: the samples a smooth vertex keeps for where its BSDF ray cannot go are chosen by the face alone and weighed by the pdf evaluated there.

Each perfectly smooth vertex saves a BSDF evaluation and a shadow ray whose MIS weight is about zero. The image is unchanged in expectation.

- **Falcor:** `RenderPasses/PathTracer/PathTracer.slang` `handleHit`: `applyNEE = kUseNEE && hasNonDeltaLobes`; hit-side MIS applies only to light-sampled paths. Its lobes under α 0.0064 (`kMinGGXAlpha`) become true deltas (biased); ours keeps the GGX lobe and stays unbiased.
- **Ours:** roughness 0 clamps to α ≈ 2e-6 (`shaders/gltf_material_eval.h.slang` `MICROFACET_MIN_ROUGHNESS`). `pathTraceOneBounce` traces a shadow ray at every vertex unless the contribution is exactly 0, which a near-delta lobe never gives.
- **Where it pays:** 1TEST's bar, counted in its .duf: Lamp_02 ×22, bottles ×18, Glass ×12, Spotlight_02 ×9, Bulb ×3, Rack ×3, all refraction 1, roughness 0. Every figure's tear film, cornea and eye moisture: two or three clear layers per eye path, their shadow rays crossing lashes and hair (any-hit). A guess, unmeasured: 1-3% of a club frame, more in eye close-ups.
- **Change:**
  - Gate on the lobes after the regularisation block (it roughens smooth metal on DLSS frames): every weighted lobe at α ≤ `CLEAR_CROSSING_ALPHA`, none diffuse. Not `bounce.glassEvent`, which admits 1% transmission over a diffuse lobe and stops with the glass budget.
  - DIRAC lights keep their sample: a point light's catchlight comes only from it.
  - A "no light sample here" flag in `LightPick` for the four hit-side weights. Zeroing the pick isn't enough: `computeEmitterHitMisWeight`'s tree branch and `sizedLightNeePdf` rebuild it from `pick.pos` and `pick.normal`.
- **Risks:** a sphere light in slightly rough glass moves its variance to the BSDF side. Not via `lastSamplePdf = DIRAC`: escaped rays would read the background.
- **Difficulty:** Easy — a flag through the hit-side weights; the lobes are known.
- **Check:** a unit test like `LightPick.ASphereSampleAndItsBsdfHitsGiveItOnce` (`tests/test_light_pick.cpp`). Frame time on 1TEST's bar and a face close-up, idle GPU: timing, so no ask.

### Light samples through frosted thin glass — Easy — done 2026-11-06

Done (renderer 7e8188d); see improvements.md's Done table. Checking the targets found them lowered at the 0.1 cap, which was meant to be a clear crossing but rounded to rough as GGX alpha. So the main change is the rule itself (perceptual, one reading of the roughness for shadow rays and the path); rough thin glass past the cap samples through as below.

A bulb in a frosted envelope and a flame in candle wax get light samples, not only lucky bounces: less sparkle while moving, a faster still.

- **Falcor:** `RenderPasses/PathTracer/PathTracer.slang` `handleHit` samples the lower hemisphere when the BSDF has a non-delta transmission lobe; `path.setLightSampled(upper, lower)` keeps the hit-side pdf consistent.
- **Ours:** `pathTraceOneBounce` sets `bothSides` from diffuse transmission or hair only, so a light behind rough specular transmission gets no sample, and shadow rays stop at glass rougher than `CLEAR_CROSSING_ALPHA` (`getShadowTransmission`). The back-side BTDF, far-side shadow offset and the crossing ray's DIRAC rule exist.
- **Where it pays:** 1TEST, read from code, not seen running: the 6 Bulb_01 envelopes (roughness 0.15, α 0.0225) around the Bulb_02 emitters, and the 19 wax candles (roughness 0.447), whose tops see the Flame emitter from behind. A room path reaching an envelope also samples the emitter inside.
- **Change:** add rough thin transmission to `bothSides`: above `MIN_TRANSMISSION`, thickness 0, not water or thin scatter, and rough by one helper shared with `getShadowTransmission`. The two read roughness differently today (`materialAlpha` carries the clamp, the detail multiplier and anisotropy) and can disagree across 0.01, counting the light twice; `clearCrossing` has the same latent mismatch.
- **Risks:** any overlap with a clear crossing double-counts. Volume glass stays out, so the candles leave this rule if the Thin Walled lowering makes them solid. Rough glass lit only from the front gets a little noisier: the pick stops culling lights behind it.
- **Difficulty:** Easy — one condition and one shared helper; the MIS rule already follows.
- **Check:** a unit test that the helper and `getShadowTransmission` agree. A render test (a rough pane between a sphere light and the camera, equal means with the light sample on and off): ask first. The user looks at 1TEST's bulbs and candles while moving.

### Thin-walled glass reflects like a pane: both faces count — Moderate — done 2026-11-06

Done (nvpro_core2 8036373, renderer 58703f3): FV_materials_pane from the lowering, `GltfShadeMaterial::plate`, `PbrMaterial::plate`; see improvements.md's Done table. The four places agree through `bsdfDielectricFresnel` and `bsdfIsPlate`. Its tests found an upstream thin-walled transmission bug, fixed with it. The library count did not finish.

A pane drawn as one polygon reflects what both its faces would, about 7.7% head-on instead of 4%. Lamp glass and car windows read as glass at night.

- **Falcor:** `Falcor/Rendering/Materials/BSDFs/DielectricPlateBSDF.slang`: F = r1 + t1² r2 / (1 − r1 r2). Dead code in 9.0 (nothing instantiates it; its transmission uses a fixed 1.005 ratio): take the formula only.
- **Ours:** Thin Walled is not read, and all DAZ refraction lowers thin-walled (`figure/materials/lower.cpp`). `computeLobeWeights` (`nvshaders/bsdf_functions.h.slang`) weighs one interface, `btdf_ggx_smith_*` transmit 1 − F once, and `getShadowTransmission` passes 1 − `schlickFresnel(ior)`. At 60° a pane reflects about 9%, real glass about 15%.
- **Where it pays:** counted from the .duf files: 1TEST's 40 thin glass materials (lamps, spots, bulbs), heavyScene's 6, 7TEST's car glass (6), any glasses lenses; the casino and Santorini have none. Offline estimate at IOR 1.5: reflection about 1.9× head-on, transmission about 4% lower.
- **Change:** for refractive surfaces with Thin Walled on, except the eye films (`tearFilm`, `chamberIor`), a row bit switches to the plate Fresnel, per polarisation: R_s' = 2R_s/(1+R_s), R_p' = 2R_p/(1+R_p), averaged. That gives 15.2% at 60°; the unpolarised 2r/(1+r) gives 16.4%. Use it in the lobe weight, the microfacet Fresnel, `getShadowTransmission` and the clear-glass guide.
- **Risks:** a pane modelled as a closed box with Thin Walled on would count four faces. Tear film and cornea stay single-interface. Iray's thin-walled Fresnel may be single-interface, so this moves from Iray toward physics. Count the library's Thin Walled-on surfaces first (`pnpm library:materials`).
- **Difficulty:** Moderate — a new lowering bit, and one Fresnel in four places that must agree.
- **Check:** unit tests: F_plate(1.5, head-on) = 0.0769, R + T = 1 for a clear plate in the furnace. The user looks at 7TEST's car windows and the club's lamp glass at night.

### Shadow rays as inline ray queries inside the RT pipeline — Easy — done 2026-11-08

Done; see improvements.md's Done table. Both techniques now trace shadow rays inline (`traceShadowInline`, `shaders/raytracer_interface.h.slang`); `--ptInlineShadow 0` brings back the any-hit path for an A/B. Timed at 1920x1080 with the user's settings, one exe, sessions alternating:

| Scene | Moving frame's path trace | Still frame at 4 samples, Auto SPP off (saved camera; after an orbit) |
|---|---|---|
| 1TEST | 2.53 → 2.08 ms (−18%) | 37.6 → 31.8 ms (−16%) |
| 7TEST | 10.05 → 8.53 ms (−15%) | 184.7 → 161.5 ms; 169.1 → 147.3 ms (−13%) |
| 10TEST | 3.26 → 2.75 ms (−16%) | 66.7 → 57.5 ms; 62.3 → 54.6 ms (−12 to −14%) |

The still's mean brightness matched to five digits each time. Two traps for the next timing:
- A still's frame under Auto SPP isn't a fixed amount of work: a first pass read 1TEST's still frame as 22% slower inline. Fix the samples a frame.
- Now and then a session ran 7-8× slower on everything, at full clock, with either variant. Drop such a session and run it again.

Shadow rays through hair, lashes and cutouts might get cheaper with the alpha test run in raygen instead of in any-hit shaders. They might also get slower; only a timing says.

- **Falcor:** `RenderPasses/PathTracer/TracePass.rt.slang` `VisibilityQuery::traceVisibilityRay` calls `SceneRayQuery::traceVisibilityRay` (`Falcor/Scene/RaytracingInline.slang`) inline, while path rays go through `HitObject::TraceRay` and `ReorderThread`.
- **Ours:** `TraditionalRaytracer::TraceShadow` (`shaders/raytracer_interface.h.slang`) traces through the shader binding table, and `rahitShadow` runs `shadowCrossSurface` per candidate. `RayQueryRaytracer::TraceShadow` has the same logic inline, but only the compute technique uses it, which the app no longer runs (`docs/pathtracer-perf-audit.md`, tier 1). Ray queries already run in `rgenMain` for `dlssTraceSkipThinGlass`.
- **Where it pays:** shadow rays meeting non-opaque instances: skin, hair caps and root fades, lashes, brows, woven cutouts, glass. Measured in the strand-split probe (`docs/improvements.md`): fibre shadow rays were about 4.9 ms of an 18.6 ms moving trace, and the expected-transmission change added any-hit work since. 1TEST (three long-haired figures) and 10TEST. The gain is unmeasured: the old ray-query against RT comparison was whole-technique and confounded by Sobol's table.
- **Change:** a specialization constant in `TraditionalRaytracer::TraceShadow` that runs the `RayQueryRaytracer` body, with `RAYQUERY_USE_OPACITY_MICROMAP` on `rgenMain`; then an A/B on one exe.
- **Risks:** it may be slower: the inline loop's state sits in raygen beside the path state (the ray-query build was register-bound at 255), and any-hit dispatch is cheap on Ada. Candidate order differs, so results aren't bit-identical.
- **Difficulty:** Easy — the code exists: one switch, then a timed A/B.
- **Check:** timing on an idle GPU, the narrowest form: the `--quick` harness's moving trace and still frame for each variant. Timing, so no ask.

### Tinted thin glass deepens at a slant — Easy — done 2026-11-07

Done as planned (nvpro_core2 `bsdfThinTintAtSlant`, `bsdfThinPaneTint`; the renderer's `getShadowTransmission`, `dlssPaneTint`, `dlssCrossingTint`): one rule in the transmission lobe's tint, so eval and sample agree, in the shadow rays through panes (by the triangle's face) and in DLSS's see-through tint. Thin scatter surfaces are left out: their transmission colour stands for a medium. Measured on the lobe: the car glass's 0.77 reads 0.726 at 60 degrees and 0.704 toward grazing. Two DAZ legacy glasses in the closure probe moved with it (DAZ Default glass's transmission -1 to -3%, an UberSurface lens -0.5%), the baseline rewritten. The renderer's RENDERING_ARCHITECTURE.md, Shadow rays. Not looked at in 7TEST.

A tinted pane absorbs along a path that lengthens with angle, so the car's tinted windows get a little darker seen obliquely, as real glass does. Face-on nothing changes.

- **Falcor:** `Falcor/Rendering/Materials/BSDFs/BeerBTDF.slang`: Beer absorption over a fitted path length. Unused in 9.0, and backwards: its path comes out longer face-on than at grazing. Borrow the physics, not the code.
- **Ours:** the thin-walled tint is the same at every angle in `btdf_ggx_smith_eval` and `btdf_ggx_smith_sample` (`nvshaders/bsdf_functions.h.slang`) and in `getShadowTransmission`; `applyVolumeAttenuation` acts only when thickness > 0.
- **Where it pays:** counted from the .duf files: the only tinted thin glass is 7TEST's Mercedes, 6 materials. Glass and Glass_Dark are about 0.77 / 0.84 / 0.83, Glass_red (the tail lights) 1 / 0.64 / 0.64; the club's and apartment's thin glass is untinted. Offline estimate, T^(1/cos θ_t) at η 1.5: a side window at 60° goes from 0.77 to 0.73, 0.70 at grazing; the tail lights' green and blue from 0.64 to 0.58.
- **Change:** in the thin branch, raise the transmission tint to the power 1/cos θ_t, with cos θ_t from the shading normal and `mat.ior`, in eval and sample alike. The same factor goes in `getShadowTransmission` and the DLSS clear-glass albedo.
- **Risks:** a small payoff, on one asset. Iray doesn't do this (DAZ authors the tint per crossing): the physical target, but tell the user. Eval, sample and the shadow ray must agree or MIS breaks. A tinted thin lamp shade deepens too.
- **Difficulty:** Easy — one factor, in three places that must agree.
- **Check:** a gtest in `tests/test_bsdf_lobes.cpp`: the tint face-on, tint^(1/cos θ_t) at 60°, eval agreeing with the sample weight. The user looks at the car's side windows in 7TEST at a slant.

### Judge a bounce's roughness by the lobe that took it — Easy — done 2026-11-07

Done (nvpro_core2 `bsdfLobeRoughness`, renderer `eventRoughness`): see improvements.md's Done table. Sheen counts as rough (1), since its lobe is broad at any roughness.

A bounce off a rough lobe counts as sharp whenever the material also has a sharp one, so the indirect firefly clamp, the lobe mixture and skin simplification can miss it. This is the live path tracer, not reuse.

- **Falcor:** `Falcor/Rendering/Materials/StandardMaterialInstance.slang` `isSampleRough`: rough when the sampled lobe is diffuse or rougher than the threshold; the base class (`IMaterialInstance.slang`) falls back to the sample's pdf.
- **Ours:** `shaders/gltf_pathtrace.slang` `eventRoughness` takes the smoothest of the specular, second lobe and clearcoat, on purpose, "so a wrong guess clamps less, not more". It feeds `pathRoughness`, `prefixIndirect` (the clamp), `ePtLobeMixtureDirect` and scatter simplification. `bsdfSampleCore` (`nvshaders/bsdf_functions.h.slang`) already returns the lobe it chose; our call drops it.
- **Where it pays:** only where one glossy lobe is at or under 0.1 (`DIRECT_PATH_ROUGHNESS`) or 0.15 (`SCATTER_SIMPLIFY_ROUGHNESS`) and the bounce came from a rougher one: a sharp top coat or clearcoat over a rougher specular (PBRSkin's top coat, clearcoated leather, car paint). Two broad skin lobes change nothing. Read from code; how often it happens is unknown.
- **Change:** keep `bsdfSampleCore`'s return value and take `eventRoughness` from that lobe (the clearcoat and second lobe their own roughness, the rest the base), through a small helper in nvshaders that the CPU tests can reach.
- **Risks:** the clamp catches more paths and darkens what it catches; the lobe mixture turns off, and simplification on, sooner.
- **Difficulty:** Easy — a returned value kept, a few lines in the path loop.
- **Check:** a case in `tests/test_bsdf_lobes.cpp`: the returned lobe's frequencies match the lobe weights. A look for the user: a still of 10TEST's face and 1TEST's leather, for fireflies and for dimmer reflections of the lights. An energy number, ask first.

### Filtered texture lookups at the camera hit on moving frames — Moderate

If distant fine textures crawl in the moving view, filtering the camera hit's lookups on DLSS frames could steady them. Whether there is crawl to fix comes first.

- **Falcor:** `RenderPasses/PathTracer/PathTracer.slang` `createTextureSampler`: with `primaryLodMode` at `RayDiffs`, the camera hit samples with anisotropic gradients from `computeDerivativesAtPrimaryTriangleHit` (`RenderPasses/PathTracer/LoadShadingData.slang`). It is opt-in: the default is `Mip0`, so Falcor ships sharp lookups like ours.
- **Ours:** one isotropic footprint, `rayConeWorldFootprint` × texel density × `texGradScale` (`shaders/gltf_pathtrace.slang`); the app never sends `ptTexGradScale`, so every hit reads mip 0. `docs/improvements.md` ("Every texture is sampled at mip 0") keeps the camera ray sharp for Ray Reconstruction on purpose; the bounce-footprint version came out 0.5% brighter and wasn't kept.
- **Where it pays:** DLSS frames only, by judgement, not seen: at one jittered sample a pixel, distant high-frequency maps alias as the view moves, and RR has to treat that as noise. 7TEST's street, facades and signs at night; 1TEST's floor tiles. The still's accumulation already supersamples.
- **Change:**
  - First, on `ePtUseDlss` frames and the camera ray only, apply the existing isotropic footprint through `getTexture`'s `SampleGrad` path, scaled by the render-to-display ratio: a one-line A/B of whether filtering helps RR at all.
  - Only if it does, anisotropic ray-differential gradients: `rayConeWorldFootprint` divides by |N·V| and over-blurs grazing floors.
- **Risks:** if RR already hides the crawl, drop it. RR's albedo guide must use the same lookups. A wrong bias blurs. It reverses the backlog's choice of a sharp camera ray.
- **Difficulty:** Moderate — new derivatives at the first hit on DLSS frames; the first A/B alone is Easy.
- **Check:** by eye first: the user orbits 7TEST's street and 1TEST's floor in the moving view and looks for crawling texture; then the same with the change.

### Smooth reflections spend their own bounce budget — Moderate

If the moving view's bounces are ever cut for speed, mirrors, chrome and polished bar tops would keep their reflection chains while diffuse interreflection is what gets cut.

- **Falcor:** `RenderPasses/PathTracer/PathState.slang` `BounceType` (Diffuse, Specular, Transmission) with packed counters. `RenderPasses/PathTracer/PathTracer.slang` `generateScatterRay` counts a reflection as Specular only at roughness ≤ `specularRoughnessThreshold` (0.25). `PathTracer.h` `StaticParams` defaults: 3 diffuse, 3 specular, 10 transmission.
- **Ours:** `pt.surfaceDepth` counts every event except fibres (`hairBudget`), clear glass (`glassBudget`) and water. `ptMaxDepthDlss` caps a DLSS frame (`src/sample_schedule.hpp` `frameMaxDepth`). `lastVertex` is decided before the BSDF sample; the event's roughness is known only after it.
- **Where it pays:** only if the moving cap comes down. Measured on an office scene: 15.3 ms at 3 live bounces against 27.9 ms at 8. The saved settings were `rtxMaxBounces` 10 and `rtxMovingBounces` 0, which `frameMaxDepth` reads as "same as the still", with glass at 16: there, almost nothing to gain. Since 2026-11-09 the defaults are 32 on the still and 8 while moving.
- **Change:** decide per material, as `glassEvent` does: a mirror event for metallic ≥ 0.9 and α at or below a threshold, known before sampling, spending its own budget the size of the glass one.
- **Risks:** where diffuse light is cut, the moving view is darker than the still, a step at the hand-off (`ptMaxDepthDlss` has the same issue today). Cost rises in mirror-heavy scenes. Classifying after sampling would break the last-vertex shortcut.
- **Difficulty:** Moderate — every-frame path state and the last-vertex rule.
- **Check:** a gtest on the budget and schedule. The user sets moving bounces to 3 and looks at a mirror or chrome in view, against today's 3.

### Nested media as a short priority list — Moderate — done 2026-11-10

Done (renderer 07f100a): two media deep, the path in the one it entered last, no priorities (DAZ has no channel for one, and "last entered" gives the same boundary where two solids overlap). See improvements.md's Done table, and its open item "A drink a hair short of its glass": the apartment's wine stops 10 to 40 micrometres short of its glass, which nesting cannot close.

Wine in a glass or a drink with ice would bend light by the right ratio where the two touch, instead of as if each met air. Today's DAZ scenes don't need it; solid glass would.

- **Falcor:** `Falcor/Rendering/Materials/InteriorList.slang`: two slots of material ID and a 4-bit priority, `handleIntersection`, `sortSlots`, `isTrueIntersection`; `InteriorListHelpers.slang` `computeOutsideIoR`. `RenderPasses/PathTracer/PathTracer.slang` `handleNestedDielectrics` skips a lower-priority boundary met inside a higher-priority medium as a false hit, at most 16 in a row. The list is 8 bytes of path state.
- **Ours:** one medium: `pt.isInside`, toggled by any transmission through thickness > 0 in `pathTraceOneBounce`, plus `pt.volumeMedium` and `frontFaceLeavesMedium`. `evaluateMaterial` (`shaders/gltf_material_eval.h.slang`) sets the IOR pair to (1, ior) or (ior, 1) only. `docs/lighting-audit.md` lists "One `isInside` flag — L. Low impact": an absorbing box re-enters "inside" at its back face.
- **Where it pays:** nothing in today's DAZ scenes, read from code: DAZ refraction lowers thin-walled, and the only media are skin walks. It pays for glTF props with `KHR_materials_volume`, and for the apartment's wine once the Thin Walled lowering makes it a solid. It also fixes the audit's re-entry bug.
- **Change:** two slots, priority from a lowering rule (liquid below glass); `handleIntersection` on transmission, false-hit rejection with a counter, the outside IOR from the list. Shadow rays keep the top medium only.
- **Risks:** the walk's medium rules (`frontFaceLeavesMedium`, the diffuse exit) have to fit the list. Shadow-ray media stay approximate. DAZ has no priority channel, so priorities need a rule.
- **Difficulty:** Moderate — path state and the medium rules on the every-frame path.
- **Check:** unit tests of the list. Extending `tests/render/volume_transmittance.py` with liquid in glass against analytic transmittance: ask first.

### Tell the driver there are no AABBs and no recursion — Easy — measured and rejected 2026-11-07

Built and timed, then taken out: see improvements.md's Checked and rejected table. 7TEST at 1920x1080 with the user's settings, two rounds alternating the exes:

- the moving frame's path trace was 11.08 and 10.34 ms with both settings, 10.34 and 9.78 ms without;
- the still's frame was 36.5-37.3 ms either way;
- the driver's recompile after start (about 45 s of one core) came only on an exe's first start, when its pipeline was new. On warm starts the busiest thread used 0.8-1.1 s in 45 s, with or without the settings, so there was nothing for them to shorten.

Two pipeline settings Falcor makes and we don't. Neither touches the picture; expect little or no speed, and keep them if a timing is neutral.

- **Falcor:** `RenderPasses/PathTracer/PathTracer.cpp` sets `RtPipelineFlags::SkipProceduralPrimitives` when the scene has no procedural geometry (`Falcor/Scene/Scene.h` `getRtPipelineFlags`), and `setMaxTraceRecursionDepth(1)`.
- **Ours:** `rtxPipelineFlags` (`src/renderer_pathtracer_shaders.cpp`) sets only the opacity-micromap bit, from device support, and capture statistics. Every BLAS is triangles (`src/scene_residency_vk.cpp`). Both RT pipelines ask for `maxPipelineRayRecursionDepth = 2`, yet `rchitMain`, `rmissMain` and `rmissShadow` only write the payload and every trace is in raygen code, so 1 is enough and shrinks the default stack.
- **Where it pays:** every trace, if at all, by judgement. With no AABB geometry, traversal already runs no intersection work, so the gain is the compiler dropping a dead path; the hit and miss shaders are tiny, so the stack saving is small. It might shorten NVIDIA's single-core recompile of about 30 s after every start. Both unmeasured.
- **Change:** OR `VK_PIPELINE_CREATE_RAY_TRACING_SKIP_AABBS_BIT_KHR` into `rtxPipelineFlags` when `rayTraversalPrimitiveCulling` is on (nvvk enables it when the device reports it, as Ada does), and set the recursion depth to 1. Leave the micromap bit alone: setting it per scene means a second pipeline and a cold compile whenever a micromap glTF loads.
- **Risks:** none for the picture. New flags change the driver's cache key: one cold compile. The flag must go if curves or other AABB geometry arrive.
- **Difficulty:** Easy — one flag behind a feature check, and one number.
- **Check:** one timing of Casino Strip's moving frame and the 1TEST still on an idle GPU, best of several rounds, plus the driver compile thread's CPU time after start (the 11-03 method). Timing, so no ask. Keep them if neither gets worse.

## Denoiser guides and post

Five ideas about what the denoisers are told, and one post effect. Four touch primary surface replacement: where a camera ray lands on clear glass, water or a cornea, `dlssTraceClearGlass` hands DLSS-RR the surface seen through it, and Falcor's NRD guide paths do the same job with more care. Nothing here is measured. Most of it is a few lines in the DLSS shader, which ships only with `pnpm renderer:build`.

### Specular motion vectors, starting with the eyes' catchlights — Moderate — done 2026-11-07 (step 0 2026-11-06)

Step 0 done (renderer c1268f0); see improvements.md's Done table. The radius is measured from the mesh's vertex normals rather than taken as 7.8 mm times a scale, and the distance is counted from the iris depth RR already has (R/2 less it), so the virtual point lands R/2 behind the film.

Step 1 done 2026-11-07: see improvements.md's Done table and the renderer's denoising.md (The motion of reflections). RR is given `pInMotionVectorsReflections` on every pixel: a reflection's mirror image (the hit distance beyond the first hit along the camera ray, where RR puts it too), moved by what it reflects and by the mirror (`mirrorImageDelta`); the surface's own motion where there is no reflection. Clear glass and water trace one mirror ray per DLSS frame (`dlssTraceMirror`), since the path reflects there on a few percent of its samples. The flat-mirror model is kept on curved paint, as RR's own guess is.

While the camera moves or a clip plays, DLSS-RR would move a reflection with what it reflects. The first step alone steadies the catchlight in every figure's eyes.

- **Falcor:** `RenderPasses/PathTracer/PathTracerNRD.slang` `handleDeltaReflectionHit` follows a deterministic mirror path on roughness-0 surfaces and writes `deltaReflectionMotionVectors`: the reflected image's motion, moving objects included (`NRDHelpers.slang` `getReflectionXform`). It feeds NRD; Falcor's `DLSSPass` is DLSS-SR only, so feeding RR is our extension.
- **Ours:** `src/dlss_wrapper.cpp` `DlssFeature::cmdEvaluate` leaves `pInMotionVectorsReflections` null, so RR builds specular motion from `eDlssSpecularHitDist`. `shaders/gltf_pathtrace.slang` captures that only when bounce 1 sampled a reflection (`captureSpecularHit`). On replaced pixels it is the glass's own reflection, while depth and normal are the background's: the mismatch RR guide 3.4.1 warns about.
- **Where it pays:** every figure's corneas, replaced to the iris; the windows in 7TEST (the Mercedes) and heavyScene. Read from code.
- **Change:**
  - Step 0, Easy alone: on cornea pixels always write `specularHitDist` as the cornea's mirror image distance, R/2, about 3.9 mm times the figure's scale. That is near the iris's depth, so RR then follows the iris. No ray.
  - Step 1: a target bound to `pInMotionVectorsReflections`, adding the reflected hit's own motion (`dlssPrevHitPos`), with one mirror ray on replaced glass and water pixels.
- **Risks:** once given, RR stops computing specular motion, so the field must hold everywhere; flipping between specular and surface motion may read as noise. A flat mirror is wrong on curved paint.
- **Difficulty:** Moderate — a new target and binding, a bounce-1 capture and an extra ray, all on the moving frame.
- **Check:** step 0: orbit close to a G9 face under DLSS-RR; the catchlight should stay on the cornea. Step 1: orbit the 7TEST car with a clip playing, timing the moving frame.

### Under water, the guide point at the depth the eye sees — Easy — done 2026-11-07

Done (renderer `dlssSeenScale`, `dlssSeenDepthRatio`, `DlssGlassPsr::seenLength`): the point is the image that holds as the eye moves across, which through flat surfaces lies on the normal through the point behind and is s n0 / n along the camera ray, per segment; Falcor's ratio, and exact head-on. Tested against Snell's law alone, down to a glass block on the floor of the water and up out of it, where what is above is seen farther. Something moving in the water is seen moving along the vertical by the squeeze at the view (cos i / (eta cos t)). Thin glass and the eye's cornea are as they were. The renderer's denoising.md, Clear glass. Not looked at under DLSS-RR.

With Ground = Water, DLSS-RR would move the floor and a figure's legs under the water with the parallax the eye sees, so they hold instead of trailing.

- **Falcor:** `RenderPasses/PathTracer/NRDHelpers.slang` `getRefractionXform`, applied at each refraction by `PathTracerNRD.slang` `handleDeltaTransmissionHit`, squeezes depth along the normal: a point s down the refracted ray lands at s/η, so a floor 50 cm down looks about 38 cm deep. Falcor applies it to motion only.
- **Ours:** `shaders/pathtrace_functions.h.slang` `dlssTraceClearGlass` sums raw segment lengths and `dlssTraceWater` uses `floorT`. `shaders/gltf_pathtrace.slang` puts `psrPos`, which DLSS depth and motion use, that far down the camera ray: a third too deep under water.
- **Where it pays:** Ground = Water only (Depth 5–300 cm, default 50, `src/lib/options.ts` `groundDepth`); no sample scene uses it yet. DAZ refractive surfaces lower thin-walled (`figure/materials/lower.cpp`, `Volume{}`), so their glass and water meshes are already exact. Thick glass comes only from glTF `KHR_materials_volume`; the cornea moves the iris under 1 mm. Read from code.
- **Change:** carry a `scale`, times `ior1/ior2` at each refraction, and a `virtualLength += hitT * scale` beside `pathLength`, which stays raw for the `floorT` test. The floor gets `floorT * ior1/ior2`. Place `psrPos` by it, so depth and motion agree.
- **Risks:** it assumes flat surfaces, as Falcor does; waves form another image. Moving things in the water need `posDelta` squeezed too. Ships with `pnpm renderer:build`.
- **Difficulty:** Easy — a few lines in two shader functions, no rays or buffers.
- **Check:** gtest the helper compiled as C++, as `tests/test_thin_scatter.cpp` does: s/1.33 head-on, Falcor's matrix at 45°, thin glass unchanged. By eye: Ground = Water at 1 m, a figure in it, orbit under DLSS-RR; floor tiles and legs should hold.

### Guides that follow the layer that makes the colour — Easy — done 2026-11-07

Done, both steps (renderer `DlssGlassPsr::through`, `dlssReflectionShare`, `dlssSeeThroughAlbedo`). The surface behind clear glass comes as it comes through: each glass's base colour, a volume's and the water's absorption, and thin panes skipped inside the traversal by their base colour factor, counted only in front of the nearest hit (which also fixes the pane count's old over-count). Where the reflection's share passes 0.5 the guides keep the glass's or water's own normal, depth and motion; the roughness follows the share. Water switches at about 82 degrees from the vertical. The renderer's denoising.md, Clear glass. Not looked at under DLSS-RR.

Through tinted glass, and across water or windows seen edge-on, DLSS-RR would be told what makes up the pixel: the tint, and the reflection where it outweighs what lies behind.

- **Falcor:** `RenderPasses/PathTracer/PathTracerNRD.slang` `handleDeltaTransmissionHit` ends the guide chain at a material whose `volumeAbsorption` passes 100 (`semiOpaque`). On reflected guide paths, glass follows reflection or transmission, whichever has the larger albedo. At the primary hit Falcor picks neither; preferring the reflection there is RR guide 3.4.1's advice.
- **Ours:** `shaders/pathtrace_functions.h.slang` `dlssIsClearGlass` tests transmission, roughness and opacity only. DAZ glass lowers thin-walled with no attenuation, tinted by its base colour (`figure/materials/lower.cpp`). The guide albedo in `shaders/gltf_pathtrace.slang`, a Fresnel blend with the glass's colour, leaves that tint out, and water's `GROUND_WATER_ABSORPTION` too. Depth, normal and motion switch to the background at every angle. The renderer's `docs/denoising.md` says tinted glass is left alone; it isn't.
- **Where it pays:** tinted bottles and drinks at the 1TEST club's bar; the 7TEST car's and heavyScene's windows edge-on; Ground = Water from a low camera, where water's Fresnel passes 0.35–0.6 beyond about 80°. Read from code.
- **Change:**
  - First: multiply `psr.albedo` by the crossed glass's base colours and the water's `exp(-GROUND_WATER_ABSORPTION * floorT)`. Deterministic, no edge.
  - Then, if wanted: w = F / (F + (1−F)·luminance(T)); blend albedo and roughness by w, keeping the surface's own depth, normal and motion where w > 0.5.
- **Risks:** the w = 0.5 contour is a guide edge that may show as a line across the water.
- **Difficulty:** Easy — arithmetic in the existing chain; the DLSS shader relinks.
- **Check:** gtest the helpers. By eye under DLSS-RR: orbit past the 1TEST bar's bottles, then Ground = Water at 2–3 m from a low camera.

### Behind glass, a surface keeps its metal and its gloss — Easy — done 2026-11-07

Done as planned (renderer `dlssSpecularAlbedo`, `dlssTraceClearGlass`, `dlssTraceWater`; denoising.md, Clear glass), but for the specular guide: the surface's is added to the glass's own, less the glass's Fresnel share, not blended by it, which would leave a matte surface behind glass about F squared of specular albedo against the glass's reflection of F. With it, the named metals' edge tint in the same guide (`dlssEdgeTintShare`). The tint change ("Guides that follow the layer that makes the colour") is not in it. Unit-tested where it can be (the tint's share against the lobe); the guides themselves not looked at.

A metal or glossy object seen through a window would give DLSS-RR the same description as when seen directly, so its reflections aren't smeared as texture.

- **Falcor:** `Falcor/RenderPasses/Shared/Denoising/NRDHelpers.slang` `getMaterialReflectanceForDeltaPaths`: a non-metal gives its diffuse albedo, a full metal its pre-integrated GGX specular. `RenderPasses/PathTracer/PathTracerNRD.slang` `handleDeltaTransmissionHit` uses it for the surface found through glass.
- **Ours:** `shaders/pathtrace_functions.h.slang` `dlssTraceClearGlass` returns the base colour and no specular; `dlssTraceWater` ignores `infinitePlaneMetallic`. In `shaders/gltf_pathtrace.slang` a surface seen directly gets `guideAlbedo *= 1 - metallic` under `ePtUseDlss` and a full specular albedo (metal tint, second lobe, clearcoat). The replacement branch puts the base colour back and keeps the glass's own 4% specular. RR guide 3.5 asks for both.
- **Where it pays:** chrome or glossy trim in the 7TEST Mercedes' cabin, fittings behind glass in heavyScene and 1TEST, a metallic ground under Ground = Water. Narrow: the iris has its specular set to 0 under the tear film (`figure/materials/lower.cpp`, `underFilm`), so eyes don't change. Read from code.
- **Change:**
  - Factor the primary hit's specular albedo into a helper.
  - In `dlssTraceClearGlass`, return the helper's value and `baseColor * (1 - metallic)`, the latter under `ePtUseDlss` only (OptiX and OIDN read the same albedo and want the surface colour).
  - Blend the specular guide by Fresnel as the albedo is; apply `infinitePlaneMetallic` to the water's floor.
- **Risks:** a float3 more of state, in the replacement branch only. Same lines as the tint change: ship together.
- **Difficulty:** Easy — the primary hit's formulas reused, no rays or buffers.
- **Check:** the Developer Guide Buffers thumbnails (Albedo, Specular albedo): metal behind a window should read as it does seen directly. Then, under DLSS-RR, orbit looking into the 7TEST car's cabin.

### Bloom, with a star that follows the aperture blades — Moderate — done 2026-11-07

Done: View tab › Image › Bloom (0 to 0.25, the share of the light the glow takes) and Star (shown once Bloom is on), protocol 40, `src/bloom.hpp` (see the renderer's RENDERING_ARCHITECTURE.md, *Bloom*). As planned, but for the amount's meaning: a share of the light (Falcor's lerp weights put most of it at the first level), the levels summed with geometric weights (0.65) for a long tail. The star's spikes cross the blades' edges, half the blades when even and as many when odd; its length is fixed (8% of the height), not the f-number's. EXR without it. Measured at 4K moving on 1TEST: 0.70 ms, 0.92 with a star.

Small bright lights would get a soft, long-tailed glow, and a star when the lens has blades.

- **Falcor:** `RenderPasses/SimplePostFX/SimplePostFX.cs.slang`: `downsample` (`blurFilter5x5`, a 10×10 binomial from 5×5 bilinear taps) builds 8 levels, and `upsample` lerps each toward the coarser one by `gBloomAmount`: a sum of Gaussians that keeps the image's total energy. The star, 41 taps along three fixed directions (6 spikes), runs only at half and quarter resolution (`SimplePostFX.cpp` `wantStar`).
- **Ours:** no bloom or glare in the renderer, `nvshaders/` or the app. `docs/unreal-ideas.md` already lists "Energy-conserving bloom for stills" as open; Falcor adds a compact reference and the star. Blades exist (`shaders/aperture.h.slang` `sampleAperture`), Round by default.
- **Where it pays:** night scenes: 7TEST's 39 glowing materials, the 1TEST club's 65 emitters, glints on the car's chrome. Counted from the scenes, not seen running. In linear light, so HDR output keeps it.
- **Change:** run the pyramid on the display-size HDR image after DLSS, the denoiser and the hand-off, before `shaders/tonemapper.slang` and `shaders/hdr_output.slang`. Amount about 0.02–0.04, star off, one switch in the View tab's Image section; EXR export without it. A star would be our extension: spikes from the blade count (N if even, 2N if odd) and rotation, length from the f-number, none for Round.
- **Risks:** a camera look, so off by default, given the physical-accuracy target. A sun disk or leftover firefly spreads into a halo: clamp its input. A pass more on every moving frame, its 4K cost unmeasured.
- **Difficulty:** Moderate — new passes on the SDR and HDR paths, a UI control and a protocol field.
- **Check:** a unit test that a CPU mirror of the kernels keeps the image's sum. The user looks at 7TEST and 1TEST with it on.

### OptiX's temporal denoiser across exported clips — Hard

An exported clip could be denoised with each frame carried over from the last, so skin, hair and cloth stop shifting between frames. The gain is unmeasured and likely small.

- **Falcor:** `RenderPasses/OptixDenoiser/OptixDenoiser.cpp` picks `OPTIX_DENOISER_MODEL_KIND_TEMPORAL` when a motion input is connected, seeds `previousOutput` with the input on the first frame and the last output after, with flow from `ConvertMotionVectorInputs.cs.slang`. It runs per frame of a live graph, not across stills.
- **Ours:** `src/optix_denoiser.cpp` uses the AOV or UPSCALE2X model, one shot per still: each still of an exported sequence (`src/lib/sequence.ts`) is denoised alone. The still's shader variant writes no motion vectors. The sampler's scramble (`g_sobolPixel`) depends only on the pixel and the fixed `ptSeed`, so unchanged pixels already repeat.
- **Where it pays:** clips at 12–30 fps (`clipTimes`), where frames are close. Turntables fit worst: `TURN_FRAMES` (12 to 72) is 5–30° a frame, so most of a figure is a disocclusion or a long warp, and ghosting is likely. Each frame refines to its sample cap first, so little variation may be left. Judgement, not measured.
- **Change:** measure first. If it pays: motion vectors in the still variant, then `TEMPORAL_AOV` with the existing guides, the previous output and internal guide layers kept across the sequence, reset on its first frame.
- **Risks:** OptiX 9.1 deprecates `TEMPORAL` for `TEMPORAL_AOV`. Clips need the previous frame's deformed positions across a whole still, but `src/scene_residency.cpp` drops `prevPositionTable` after `kPrevPositionsIdleFrames` (120 frames). OIDN has no temporal model.
- **Difficulty:** Hard — state across stills, motion vectors in a new variant, the temporal setup and sequence plumbing in the app.
- **Check:** ask first: the frame-to-frame difference of a short clip export with and without, a number the eye can't give. Then the user watches it.

## Debug views and tools in the app

Falcor comes with a set of debug views and counters: colour maps of any channel, a pixel inspector, per-pixel statistics, a shader clock, split-screen wipes, NaN maps and driver ray-tracing validation. We have few of them, and the Display menu offers only Clay and Normals beside the shaded view. The first five entries are views for the user's own eye. The rest are tools for agents' performance and crash work, and they should share one debug buffer, because the path tracer's push constant has one 8-byte slot left (248 of 256 bytes, counted in `shaders/shaderio.h`).

### False-colour exposure view — Easy — done 2026-11-06

Done (nvpro_core2 3f8d1f7, renderer b717414): Display › Exposure, with a legend under the modes; see improvements.md's Done table. Bands from matplotlib's inferno (CC0) at nine steps, not Falcor's polynomial. Clip and crush are read from the shown image, so they follow the curve. The cd/m² legend is left for later.

A Display mode that paints the frame in bands of stops around middle grey, clipped highlights and crushed shadows in colours of their own. It shows at a glance which lights blow out and where a face sits.

- **Falcor:** `Falcor/Utils/Color/ColorMap.slang` `colormapViridis`, `colormapInferno` (polynomial fits, BSD-3); `RenderPasses/DebugPasses/ColorMapPass` maps any channel through a colormap, with an automatic range.
- **Ours:** no colormap anywhere. `nvshaders/tonemapper.slang` builds an EV histogram for auto exposure and shows none of it. The app's meter (`src/lib/native/lighting.ts` `cameraReading`) is computed from the settings and the sun (`sunExposure`), not read from the image. `src/lib/camera.ts` `CD_PER_UNIT`: one unit of radiance is 18,000 cd/m².
- **Where it pays:** the realism batch of 11-01 found exposure and light placement the big win, judged by eye. The view answers which of 7TEST's 39 glowing materials clip, whether 6TEST Santorini's white walls blow out under the dome, whether 1TEST's face sits at skin-tone stops, how the sky clock's sunsets meter. Read from code and the scene files, not seen running.
- **Change:** a mode of the output stage (`shaders/hdr_output.slang` or the tone mapper's input), not of the path tracer: `log2(L / middle grey × exposure)` into 8 to 10 inferno bands, distinct clip colours, an optional cd/m² legend from `CD_PER_UNIT`. An entry in the app's Display menu (`src/components/DisplayMenu.svelte`). No trace recompile.
- **Risks:** the bands must use the exposure the shown image uses (physical camera or simple), or the view lies. Where the toggle and legend live is the user's call.
- **Difficulty:** Easy — one branch in a post-process pass and a menu entry.
- **Check:** unit test of the band function, compiled as C++ as `tests/test_hdr_output.cpp` does `hdr_output.h.slang`. A look for the user: on 7TEST, the signs in the clip colour should be the ones that look blown out; a grey card at the metered exposure lands in the middle band.

### A wipe against a kept frame — Easy — done 2026-11-06

Done (renderer 0d70558): Display › Wipe against a kept frame; see improvements.md's Done table. Copies of the tone-mapped image rather than a branch in the tone mapper; raw against denoised is not built.

Keep the converged still as a snapshot, change something, and drag a divider across the viewport: the snapshot on one side, the new image on the other. Looks are judged in place, not by flipping a setting and remembering.

- **Falcor:** `RenderPasses/DebugPasses/Comparison.ps.slang` `compare` (input chosen by `gSplitLocation`) with `SplitScreenPass` `onMouseEvent` dragging the divider; `RenderPasses/SimplePostFX/SimplePostFX.cs.slang` `runPostFX` shows the unprocessed source left of `gWipe`.
- **Ours:** no split or wipe anywhere. `shaders/denoiser_handoff.slang` blends `u_dlss` and `u_denoised` by weight, but only during the DLSS-to-denoiser blend; from `handoffEnd` on, the tone mapper reads the denoised image through `DisplayBuffer` (`src/denoiser_handoff.hpp`). Keep detail (`src/sample_schedule.hpp` `denoiseBlend`) mixes noise back evenly, not side by side.
- **Where it pays:** most items awaiting a look change the path trace (skin, lights, materials), so a snapshot covers them where two tone curves on one frame would not. Raw against denoised on 10TEST's face shows what OptiX or OIDN takes from pores, micro-relief, Iray flakes and woven sheer cloth. Judgement, not measured.
- **Change:**
  - a snapshot of the display image, dropped on resize;
  - in the tone mapper's pass and the HDR path: snapshot left of x, live image right;
  - a handle in the web layer over the DComp view, and a protocol parameter;
  - later, raw against denoised: a twin of the hand-off pass run every still frame while the split is on, the raw accumulation in place of `u_dlss`.
- **Risks:** under OptiX 2x upscale the raw accumulation covers only `renderSize`, so that side is half resolution. A still that is refining shows noise as difference. The drag must not fight the camera.
- **Difficulty:** Easy — one comparison in an existing full-screen pass; the app's handle is most of it.
- **Check:** a vitest of the control's state. A look for the user: on a converged still, snapshot, change the exposure, drag the divider; the left side stays the old frame.

### Display views for material, instance, mesh density and back-facing normals — Easy — done 2026-11-08

Done (renderer 8874512, protocol 52); see improvements.md's Done table. Display has a second row of views: Material, Object, Density and Facing.
- **Object** colours each part of a prop: a figure's body, each garment, the hair. That is the mesh's owner (`GltfRenderNode::ownerID`), not the render node: a figure's surfaces are render nodes of their own, so a node's colour would only repeat Material.
- **Density** is the triangle's size (the side of the square of twice its area), viridis over 0.5 mm to 50 cm, a tenth of the ramp for each subdivision level. That is world size, not screen size, so it holds still as the camera moves.
- **Colours:** ids by `idColor` (`shaders/debug_colors.h.slang`), not `hashToColor`. Its hue steps by the golden ratio, so neighbouring indices are always far apart, which a hash can't promise.
- **Left out:** the shading-path view (MaterialType).

More Display modes, each a full-frame colour map: which surface this pixel is, how finely the mesh is cut here, where a bump tilts away from the eye, and which shading path a first hit takes.

- **Falcor:** `RenderPasses/SceneDebugger/SharedTypes.slang` `SceneDebuggerMode` (MaterialID, InstanceID, TriangleDensity, BackfacingShadingNormal, MaterialType, lobe albedos); `SceneDebugger.cs.slang` colours ids by `pseudocolor`, density through viridis, and stripes where dot(N, V) ≤ 0.
- **Ours:** `shaders/shaderio.h` `Visualization` has material channels, `eTriangleID` (coloured by `hashToColor` in `shaders/common.h.slang` `applyVisualization`) and `eFaceOrientation`; no material, instance, density or back-facing view. The app's Display menu (`src/components/DisplayMenu.svelte`: Clay, Normals) goes through `view.set display` and `setVisualization` (`src/fv_view.cpp`) into the `USE_VISUALIZE` variant, where new modes can join it.
- **Where it pays:** a DAZ figure carries dozens of surfaces. Material tells 10TEST's eye moisture from cornea from sclera, or which garment layer a pixel is. Density checks the detail steps (did a far item drop a level). Back-facing finds normal-map tilts on skin micro-relief and woven cloth. A shading-path view (walk, thin scatter, fibre, woven, clear glass, flakes) is our MaterialType. Read from code, not seen running.
- **Change:** four or five cases in `applyVisualization`, whose signature gains the material index (in scope at its call in `shaders/gltf_pathtrace.slang`); `hashToColor` for ids, viridis from `ColorMap.slang`, the triangle's world area from its three positions; entries in the Display menu.
- **Risks:** `makeVariantKey` turns any visualization but `eRendered` into the visualize variant, which isn't embedded, so new modes cost what Clay does: the first switch builds inline (Slang about 2 s, the driver's pipeline 10-25 s cold, improvements.md), later ones come from the caches. Lobe albedos per surface are already measured on the CPU (`figure/tools/closure_probe`); a per-pixel view adds only what textures do.
- **Difficulty:** Easy — cases in an existing switch, in an existing variant.
- **Check:** unit test that `hashToColor` separates neighbouring material indices. A look for the user: on 10TEST, Display → Material, the eye's parts in different colours.

### A map of where each pixel of a still stopped — Easy — done 2026-11-11

Built as Display › Samples (protocol 66): the convergence image's second channel is the pixel's samples,
negative until it converged (`adaptiveStateValue`), drawn by `SampleMap` in place of the tone mapper.
Found first: at the saved settings (cap 64, Exact) the stop is off, and Fast's minimum of 64 and
Balanced's 128 are at or past that cap, so no pixel can stop early at any quality; the menu says so.

A Display mode that colours each pixel of a Refined still by the samples it took before the adaptive stop let it go. It shows where a final still's leftover noise is accepted.

- **Falcor:** `RenderPasses/PathTracer/PathTracer.cpp` `kInputSampleCount` treats samples per pixel as an image (there an input, for variable sample counts); `RenderPasses/DebugPasses/ColorMapPass` shows any channel through viridis.
- **Ours:** `processPixel` (`shaders/gltf_pathtrace.slang`) writes `eConvergence = float4(second, stop ? 1 : 0, 0, 0)`, and the warp vote before any trace tests `.y > 0`. The host only counts the pixels still sampling, to end the still (`adaptiveActive`). Nothing keeps a pixel's sample count. The app runs the stop on every still not set to exact (`src/lib/native/rtx.ts`).
- **Where it pays:** on 10TEST and 1TEST Camera 3, whether pores, lashes and hair ran to the cap or stopped early; on 7TEST, whether the 39 glowing materials hold the still open; on 6TEST, how much of Santorini's sky stopped at `adaptiveMin`. `adaptiveThreshold`, `adaptiveMin` and the relax table (`src/adaptive_relax.hpp`) can then be set on evidence. Read from code, not seen running.
- **Change:** write `y = stop ? samples : -samples`; `samples` is in scope there and the vote's `> 0` test is unchanged. Then a Display mode in the output stage beside the false-colour view, `log2(samples)` through viridis, or a dump command like `render.capture` for scripts.
- **Risks:** a changed write in the embedded shader, so the renderer needs a relink. The slot is shared with `eDlssResponsivity` on DLSS frames: the view means something only on a still. A converged pixel in a busy warp samples on, so the number is samples taken, not when it first converged.
- **Difficulty:** Easy — one write in an existing branch, and a post-stage view.
- **Check:** unit test of the encode and decode beside `tests/test_adaptive_stop.cpp`. A look for the user: on a Refined still of a figure, a flat backdrop or sky reads `adaptiveMin`, hair and skin at or near the cap.

### Pixel readout: what is at this pixel, and how bright — Moderate — done 2026-11-07

Done as step 2 alone, which covers step 1: the one-thread mode (`ePtInspectPixel`) reads the frame's image at the pixel too, so no texel copy was needed. Display › Pixel readout in the app: a click reads out instead of selecting, and a card beside the pixel shows the surface's name, its evaluated colour, roughness, metal and IOR and what else it has (transmission, emission in cd/m², coat, sheen, a scattering medium's albedo, opacity), and the brightness in cd/m² and in stops from middle grey at the exposure, at so many samples; it reads again every 250 ms while the still refines. It takes the push constant's last slot (`pixelInspect`, 256 bytes now); it shares the probe's branch rather than adding one. The renderer's RENDERING_ARCHITECTURE.md, The pixel readout. Not looked at in the app.

Point at a pixel and read its evaluated material (base colour after textures, roughness, IOR, emission) and its linear radiance in cd/m². "Does it look too dark" becomes a number in the app.

- **Falcor:** `RenderPasses/PixelInspectorPass/PixelInspector.cs.slang` `main`: one thread at `gSelectedPixel` rebuilds the shading data, evaluates the material and writes `PixelData` (`PixelInspectorData.slang`: normals, UV, material, IOR, roughness, emission, lobe albedos, linear colour, luminance, instance, primitive).
- **Ours:** which surface a click hits exists: with `view.set pick "mesh"` (`src/fv_view.cpp`) a click resolves through `m_map.pick` to `selection.surface` (`GltfRenderer::pickAt`, `src/renderer_selection.cpp`), and the app's Surface panel shows its authored values. Nothing returns the evaluated values or the pixel's radiance. Agents already read radiance with `render.capture` and `scripts/fv.py` `region_mean`.
- **Where it pays:** an iris pixel's IOR and roughness on eyeTest or faceTest; a 7TEST casino sign's emission and its brightness after exposure (`src/lib/camera.ts` `CD_PER_UNIT`, 18,000 cd/m² a unit); a 6TEST wall's albedo against the dome; a 10TEST strand's absorption. Read from code, not seen running.
- **Change:**
  - step 1: a host command `render.inspect {x, y}` copying one texel of the accumulation, albedo, normal and depth images (no shader change), plus the pick's surface; a hover readout in a debug panel;
  - step 2: an `ePtInspectPixel` flag mode like `ePtProbeCameraMedium`, dispatched 1×1 through the existing `computeMain` and `rgenMain`, running `evaluateMaterial` at the hit into a small buffer: one uniform branch in the embedded shader, no debug variant.
- **Risks:** step 2's buffer competes for the push constant's last slot (see the NaN counter). The re-evaluation ignores regularization and the thin preview unless passed in: label which it shows.
- **Difficulty:** Moderate — step 1 is Easy; step 2 adds a flag mode and a result struct the layout test then guards.
- **Check:** unit test of the command's JSON on `FakeHostRenderer`. A look for the user: inspect a surface in `materialTest.fvscene` against its values in the Surface panel.

### Driver ray-tracing validation behind FV_RTV — Easy — done 2026-11-10

*Done 2026-11-10* (renderer 29f5a55). `FV_RTV=1` turns it on; messages go to the log and the crash trail. A clean figure with hair, posed, gives none; a bone scaled to 1e38 gives `INVALID_VERTEX_COORDINATE` and `EXCESSIVE_DEGENERATE_PRIMITIVES`. The driver's messages name no object of ours, only a primitive count. Not yet run on the user's scenes. Details in improvements.md, Done.

A diagnostic switch that has NVIDIA's driver check acceleration-structure builds, refits and traces, and log bad use before the device is lost.

- **Falcor:** `Falcor/Core/API/Device.cpp` `Device::enableRaytracingValidation` calls `NvAPI_D3D12_EnableRaytracingValidation` (needing `NV_ALLOW_RAYTRACING_VALIDATION=1`) and logs what `RaytracingValidationCallback` hears. Its Vulkan branch is an empty TODO, so the Vulkan wiring is ours: `VK_NV_ray_tracing_validation` (in the installed SDK 1.4.363), messages through a debug-utils messenger.
- **Ours:** `src/main.cpp` has diagnostic checkpoints, `VK_EXT_device_fault` and an address-binding messenger; `FV_VVL` turns on the validation layer or GPU-AV. `VulkanGpuBackend::checkInput` (`src/scene_residency_vk.cpp`) checks that BLAS inputs lie in a live buffer, not their values: NaN or exploded positions from skinning, flesh and cloth reach `refitBlas` unchecked.
- **Where it pays:** the bugs of recent weeks were of this kind: stale-TLAS clipped geometry, cloth and flesh vertices fed to refits. The 11-06 two-figure cloth device loss is already fixed (renderer 0ec14f1); this is for the next one. GPU-AV stays the tool for descriptors: the 11-04 loss, a descriptor rewritten under a frame in flight, is outside this. Read from code.
- **Change:** with `FV_RTV=1`, on the `FV_VVL` pattern:
  - `_putenv_s("NV_ALLOW_RAYTRACING_VALIDATION", "1")` before `vkContext.init`, as `main.cpp` does for the driver cache;
  - the extension and its feature struct, requested only under `FV_RTV`: nvvk's `enableAllFeatures` (`native/nvpro_core2/nvvk/context.hpp`) would switch it on in every run;
  - a second messenger for validation warnings and errors, logging them and keeping the last few in `gpu_crash_trail` for `deviceLost` to print.
- **Risks:** it slows builds and traces: set `validatedRun()` so the app's watchdog waits. NVIDIA doesn't publish its checks, so a bug may give no message, and legitimate patterns may warn.
- **Difficulty:** Easy — start-up wiring only; nothing in the frame changes.
- **Check:** unit test in `tests/test_gpu_crash_trail.cpp`: a message handed to the callback lands in the trail and the device-lost dump. Then one `FV_RTV=1` run on a two-figure cloth scene and 7TEST, reading `native.log`: offer it, or run it at the next device loss.

### Count and locate the samples the NaN guard throws away — Easy — done 2026-11-11

Built: `SceneFrameInfo::invalidSamples` (not the push constant), counted only inside the branches bad
values take; DLSS and still guides that aren't finite are now 0 and counted too; an `[invalid]` line in
native.log per accumulation that had any (`src/invalid_samples.hpp`). Not in `/stats`; no path depth.

A NaN or infinite sample is set to black today without a trace, and its pixel darkens. A counter says how many and where: 0 on the test scenes is an answer, more points at a pixel.

- **Falcor:** `RenderPasses/DebugPasses/InvalidPixelDetectionPass/InvalidPixelDetection.ps.slang` paints NaN red and Inf green in any texture; `Falcor/Utils/Debug/PixelDebug.slang` `assert` keeps failing pixels' launch indices with an atomic counter, in debug builds only (`_PIXEL_DEBUG_ENABLED`).
- **Ours:** `samplePixel` (`shaders/gltf_pathtrace.slang`) zeroes a non-finite sample's radiance silently, on DLSS frames and stills; `shaders/hair_bsdf.h.slang` and `nvshaders/bsdf_functions.h.slang` have guards of their own. DLSS-RR's guide writes (`eDlssAlbedo`, `eDlssNormalRoughness`, `eDlssMotion`, `eDlssSpecularHitDist`) have no finite check, so a bad value reaches DLSS.
- **Where it pays:** the likely sources are edge-case paths: skin walks (Dwivedi guiding, 0.2 mm media), the eye chamber behind the tear film (eyeTest, faceTest, 10TEST), fibre sampling, heavyScene's glass null-event chains. Read from code; nothing has been counted.
- **Change:**
  - a pointer, null unless counting; the guard does an `InterlockedAdd` and keeps the first 64 pixel coordinates and the path depth; the guide writes get the same test;
  - read back through `countHits`' per-frame slots, logged once per still and added to `/stats`;
  - `PathtracePushConstant` is at 248 of its 256 bytes (counted from `shaders/shaderio.h`), one 8-byte slot left: make it one shared debug block (this count, then path statistics and the pixel readout), or put it in `SceneFrameInfo`.
- **Risks:** a counter behind a null pointer is our design, not Falcor's: one uniform branch per sample in the embedded shader, not measured. If unwanted, keep it in a debug variant.
- **Difficulty:** Easy — a few lines on a branch that exists, and a readback the renderer already does.
- **Check:** unit test of the readback and decode. Offer a render test that forces a NaN (say a zero-length vertex normal, which `shaders/skinning.comp.slang` guards for skinned meshes, if the loader lets it through): above 0 at the right pixel, 0 on normal scenes.

### Per-pixel GPU time from the shader clock — Easy — done 2026-11-08

Done (renderer f3306e0, protocol 53); see improvements.md's Done table. Display › Time paints each pixel's GPU time against the frame's average, and lists what took the frame's time.
- **As planned:** the optional extension, the device clock read at the top of `processPixel` and before the result, viridis on a log scale, a `VariantKey` bit of its own (`USE_PIXEL_TIME`).
- **Beyond the plan:** the sum per first hit is by instance, not material, so the host names it by prop and node (the `time` topic). An accumulation keeps the mean of its frames' times in the convergence image, with the adaptive stop off.
- **Seen on the first run** (Mirel.glb, headless, 512²): the sky took 34-39% of the frame at 0.4-0.45 times the average pixel; the hair cost 7.5-9.8 times it, the body 3.8-4.6. The sky shows blocks: wall time counts the SM's other warps too.
- **Measured on 1TEST** (2026-11-08, 1920×1080, the user's render settings, the still at a fixed 4 samples a frame; see pathtracer-perf-audit.md's Tier 2): no hot spot. At Camera 3's pose the still's skin is the dearest, at 1.51 and 1.43 times the average sample for the two figures (26% and 8% of the frame), because it traces 1.55-1.6 times the rays (7.5 of its 13.7 a sample are walk steps, each about a third of an average ray). The hair is about average (13%, 1.05 times), and the moving frame is a quarter hair at average cost. A first reading put the skin at 2.8 times and a sofa at 2.7: the script keyed lines by name and added the costs of meshes named alike. The Check ran as hiding the club's main mesh (no hair line was named "hair"): the still fell 25% for a 32% share, 21% for 23% in the saved view, so the shares are a fair guide to where time goes but not what a removal saves, as what lies behind is traced instead.

A debug build that records how long each pixel's thread ran and shows it as a heat map. One frame says which surfaces cost most, where today that takes a run per feature switched off.

- **Falcor:** `RenderPasses/GBuffer/GBuffer/GBufferRT.slang` writes each pixel's elapsed time to its `time` output ("Per-pixel execution time"). `Falcor/Utils/Timing/GpuTimer.slang` `getCurrentTimePoint` reads NVAPI's global timer and returns 0 without NVAPI: D3D12 only, no Vulkan path to borrow.
- **Ours:** `src/renderer.cpp` adds Slang's `spvShaderClockKHR` capability "for profiling", but `src/main.cpp` never enables `VK_KHR_shader_clock` and no shader reads a clock. Costs come from whole-frame timing (`src/mcp_timing.cpp`) and toggling features.
- **Where it pays:** 1TEST's face close-up, 92.4 ms of trace in a 93 ms still frame (measured 10-30, `docs/pathtracer-perf-audit.md`), split between hair, skin walks, lashes, cloth and background lamps; on 7TEST, whether the signs or the street set the moving frame; on 10TEST, which garment is slow. Path statistics say why; time says how much. The split itself is not measured.
- **Change:** `VK_KHR_shader_clock` as an optional extension (`shaderDeviceClock`); Slang's `getRealtimeClock()` at the top and bottom of `processPixel`, the difference in an R32 image; a view of log(ticks) through viridis, and optionally a sum per first-hit material. It needs its own `VariantKey` bit: `USE_VISUALIZE`'s views replace the radiance and end the path at the first hit.
- **Risks:** under SER a thread's wall time includes waiting in the reorder and for its warp, so it measures warp cost: good for where, not for exact milliseconds. It times a debug variant, not the embedded shader, so confirm with `vk_gltf_measure`.
- **Difficulty:** Easy — an optional extension, two clock reads and an image write.
- **Check:** on 10TEST, sky reads a fraction of hair's ticks, and hiding the hair moves the frame time by about what the map sums to there. Numbers the eye can't check, so it may run without asking, on an idle GPU.

### Per-pixel path statistics: where a frame's rays and steps go — Easy

A debug build that counts rays by kind, path vertices, fibre events and skin-walk steps, per pixel and per frame. Cost questions get counts from one frame instead of a run per toggle.

- **Falcor:** `Falcor/Rendering/Utils/PixelStats.slang` `logTraceRay`, `logPathLength`, `logPathVertex`, `logVolumeLookup`, each an `InterlockedAdd` into a per-pixel texture, compiled out without `_PIXEL_STATS_ENABLED`; `PixelStats.cpp` reduces them to frame averages.
- **Ours:** nothing per pixel. The plumbing has a precedent: `pushConst.hitSignal`, an `InterlockedAdd` per material (`shaders/hit_signal.h.slang`, `PathTracer::countHits`), and `VariantKey`'s `visualize` bit to copy. Both raytracers' `Trace` and `TraceShadow` sit in `shaders/raytracer_interface.h.slang`.
- **Where it pays:** `docs/pathtracer-perf-audit.md` (measured 10-30, 1TEST Camera 3): 93 ms a still frame, 92.4 of it trace; hair hidden 89 → 84 ms, light tree off 92 → 77, bounces 1/3/4/6 at 53/75/90/92 ms, a run per feature switched off. Counts say how many shadow rays hair sends through the lock, how many steps skin walks take, how many paths reach bounces 4 to 6, and what the open aerial-perspective sun ray costs.
- **Change:**
  - a `USE_PIXEL_STATS` `VariantKey` bit, never in the embedded variants;
  - one buffer through the shared debug block (see the NaN counter): totals per kind, optionally a per-pixel image;
  - a static ray kind set before `Trace` and `TraceShadow` (the `g_hitToCount` pattern), counters in the walk and fibre loops;
  - totals by `WaveActiveSum`, one `InterlockedAdd` a warp, logged beside `mcp_timing`.
- **Risks:** atomics perturb timing: never time with it on. A count is not a cost. A 4K per-pixel image is about 33 MB a counter (arithmetic): pack or halve. In the main kernel it would cost even off (path guiding's dead code: a still 7.4 → 8.1 s, measured 10-29).
- **Difficulty:** Easy — a macro, a buffer, counters in one header and two loops; nothing ships.
- **Check:** unit test of the decode; a Slang compile test with the macro on. A plane under one light at depth 1 reads one camera and one shadow ray a pixel; then one count on 1TEST Camera 3, allowed without asking (numbers the eye can't check).

### Warp occupancy after each reorder — Easy

Histograms of how full warps are at the points that cost. With Nsight Graphics not installed it is the only window into occupancy here, but the levers it was meant to inform have been tried and closed.

- **Falcor:** `Falcor/Utils/Debug/WarpProfiler.slang` `warpUtilization(bin)` (`WaveActiveCountBits`, the first lane adds to bin × 32 + count − 1) and `warpDivergence(bin, value)` (`WaveMatch` groups lanes by value, each group's first lane records its size); `WarpProfiler.cpp` reads back and writes CSV.
- **Ours:** the path tracer's wave operations are the adaptive stop's vote and count. `TraditionalRaytracer::Trace` calls `ReorderThread(hitObj)` with no hint on every ray. `docs/pathtracer-perf-audit.md`: 2 bounces 107 ms against 77 at 3 (measured 10-30), "the mechanism is inside the driver's reorder; we can't see in".
- **Where it pays:** little. Coherence hints gave nothing twice (measured 10-24 and 10-29, improvements.md); skipping the reorder by ray type is closed ("don't try again", the audit's table); dropping the reorder on walk steps took the still 63.7 → 86.7 ms (measured 10-29); the 2-bounce hump is a setting the Render tab doesn't offer. Left: real post-SER occupancy in the walk and fibre loops. The walk-guiding row estimated warps as 8×4 screen tiles ("the per-warp longest path drops only 3%"), which warps after SER are not.
- **Change:** utilization only, inside path statistics' macro and buffer: after `ReorderThread`, in the walk loop and the fibre loop, binned by stage and bounce. Divergence, if ever wanted, by a `WaveReadLaneFirst` and ballot loop: `WaveMatch` lowers to `subgroupPartitionNV`, whose extension isn't in `main.cpp`'s list.
- **Risks:** probes beside the reorder may shift what they measure; counts in loops weigh by iterations. It may only confirm what the driver does.
- **Difficulty:** Easy — two functions in an existing debug macro; nothing ships.
- **Check:** a Slang compile test and a unit test of the histogram decode; one measurement on 1TEST Camera 3 on an idle GPU, when a performance question needs it.

### Shader print at one picked pixel, and frame-wide asserts — Moderate

printf-style tracing of one pixel's path on the user's own scene and settings, and invariant checks over every pixel. Its user is an agent debugging, not the user.

- **Falcor:** `Falcor/Utils/Debug/PixelDebug.slang` `print(msg, value)` writes a 32-byte record (the message's hash, type, data) only at the selected pixel; `assert(cond, msg)` records any failing pixel; both compile to nothing without `_PIXEL_DEBUG_ENABLED`. `PixelDebug.cpp` reads back behind a fence and maps hashes to strings from the program's reflection.
- **Ours:** `src/main.cpp` has `// #define USE_DBG_PRINTF`: uncommented and rebuilt, it turns on the validation layer's debug-printf preset. `processPixel` sets `doDebug` where the pixel equals `pushConst.mouseCoord`, but that comes from `nvapp::ElementDbgPrintf::getMouseCoord()` (`native/nvpro_core2/nvapp/elem_dbgprintf.cpp`), which reads an ImGui window the headless renderer never has: no pixel is ever selected. No asserts exist.
- **Where it pays:** the medium state through a figure's eye sockets and mouth (`frontFaceLeavesMedium`), each vertex's light-tree pick among 1TEST's 65 emitters, heavyScene's null-event pdf chain, a walk's exit on skin. Asserts: pdf ≤ 0 with nonzero weight, roulette p outside (0, 1], unnormalised directions, throughput over 1e4, each with its pixel. Read from code.
- **Change:**
  - first: set `mouseCoord` from a host command; `doDebug` and `USE_DBG_PRINTF` then work headless in a scratch build, at the validation layer's speed;
  - later: `print` and `assert` in a debug variant (Slang has `getStringHash`; the linked program's layout gives the strings), records through the shared debug block, and a `debug.pixel {x, y}` command returning the next frame's records.
- **Risks:** a variant the exe doesn't embed builds on the application thread: Slang about 2 s, the driver's pipeline 10-25 s cold (improvements.md). Fix that first or accept the wait.
- **Difficulty:** Moderate — the module is small; the reflection hash table, buffers, command and variant path are the work. The first step is Easy.
- **Check:** GPU-free unit test of record decoding and hash lookup. One run: print the first-hit material at a picked pixel of `materialTest.fvscene` and compare with the pixel readout.

## Testing and measurement

Falcor ships with a GPU unit-test harness, image tests held to near-zero tolerance, and passes that measure error and perceptual difference. We check most of the same things by hand, each time with a scratch script that isn't kept. These entries turn those checks into standing tools. None of them changes a pixel the user sees, and the ones that render run only when the user asks.

### Check the C++ and Slang struct layouts against each other — Easy — done 2026-11-06

Done: `tests/test_struct_layout.cpp` (renderer d6058bc). It reads the compiled SPIR-V's `Offset` decorations instead of Slang's reflection, so what it checks is what the GPU reads. The planted change this entry proposed would not have failed: under the scalar layout both sides use, a float3 sits alike in C++ and Slang, and so does a pointer after a lone int (8-aligned in both, measured). A bool does not, and the test's probe shows that caught. The cloth structs keep their static_asserts; the physics work had them open.

A unit test that fails, naming the field, when the host and the shaders disagree about where a field
of a shared struct sits. Today a misplaced field surfaces later as a wrong look.

- **Falcor:** `Falcor/Core/Program/ProgramReflection.cpp` and `ShaderVar` bind everything through
  reflected offsets; `Tools/FalcorTest/Tests/Slang/StructuredBufferMatrix.cpp` and `NestedStructs.cpp`
  read every field of a struct back on the GPU.
- **Ours:** `shaders/shaderio.h` records the incident: fields put beside `envSkyType` read back as
  garbage "silently", hence "Appended, not inserted" on about ten fields. The only checks are host-side
  `static_assert`s in `src/gltf_material_cache.cpp`, `src/fv_physics_gpu.cpp` (`SweepCell` against
  `ClothGpuCell`) and `src/renderer_pathtracer_shaders.cpp` (push constants at most 256 bytes).
  `tests/test_slang_compiler.cpp` already compiles Slang with no device, and
  `SlangCompiler::getSlangProgram` (`native/nvpro_core2/nvslang/slang.hpp`) exposes the layout.
- **Where it pays:** every struct the frame reads: `SceneFrameInfo` (sky, water, ground and sun fields
  keep being appended), `GltfShadeMaterial` with its `MAT_EXT_*` blocks, `PathtracePushConstant`,
  `GltfLight`, the cloth GPU structs. Read from code.
- **Change:** one gtest per struct.
  - Compile a small module that uses each struct as the shaders do: a `[[vk::push_constant]]
    ConstantBuffer` for `PathtracePushConstant`, a device pointer for `SceneFrameInfo` and
    `GltfScene`. Not a `StructuredBuffer`, which nothing reads.
  - Compare the reflected fields (name, offset, size) with an X-macro list of `offsetof`/`sizeof`; a
    field missing from the list fails. Fold the three host checks in.
  - Run it under each `MAT_EXT_*` combination the build uses.
- **Risks:** the field list needs upkeep; forcing that is the point. The compile must match the
  renderer's scalar layout (`forceGLSLScalarBufferLayout` in `defaultTarget`), as `setUp` in
  `test_slang_compiler.cpp` does. The incident happened with both sides nominally scalar, so the access
  form matters.
- **Difficulty:** Easy — test-only code, no GPU, no shader change.
- **Check:** the test itself. On a scratch branch, put a `float3` before `envSkyType`: the test names
  the field.

### A bit-exact gate for changes that must not move a pixel — Easy — done 2026-11-06

Done: `scripts/golden-gate.py` over `scripts/headless.py` (nvpro_core2 8dcc693, renderer cee1bec). Proving it deterministic found two things. First, the default physical sky differed from run to run in every pixel (about 0.6% rms), and its bake took a minute a run, so the views use a photographed dome. Second, a headless run of Mirel.glb closed before its last texture had decoded; a run now waits for the decode queue. Headless output now writes `.pfm`, because `.hdr` keeps 8 bits a channel: the one-ulp change this entry proposed (the dome's intensity 1 → 1.0000001) moved 138,408 of the helmet's 147,456 pixels, and the gate caught it. Four glTF views, about 20 s a run. The 10TEST and 1TEST crops are left out, since those scenes need the app's library and texture cooker.

One command that says "identical: yes or no" after a refactor, with a map of where it differs,
instead of an ad hoc headless A/B each time.

- **Falcor:** `tests/image_tests/renderpasses/test_PathTracerMaterials.py` (beside `Source/`) renders
  frames 1 and 256 and compares them with stored references at a tolerance of 1e-10;
  `tests/testing/run_image_tests.py` `compare_images` reports missing references, and `generate_refs`
  and `publish_ref_dir` regenerate them staged.
- **Ours:** done by hand, again and again: `docs/improvements.md` rows such as the shader_ball still,
  its OptiX denoise and an RR frame "bit-identical". `tests/golden/retained.txt` digests only importer
  and clip output; `tests/render/*.py` check analytic properties, not whole images. The seeds are
  deterministic (`processPixel`'s `xxhash32`, `sobolHash`). `scripts/physics-gate/gate.py` already
  runs this pattern for physics.
- **Where it pays:** most path tracer perf work is refactors that must not change the picture:
  payload packing, hoisting, variant splits, the pipeline review's items. Read from code and the
  improvements rows.
- **Change:** `scripts/golden-gate.py`, shaped like the physics gate.
  - A short list of views: shader_ball, a 10TEST face crop, a 1TEST light-tree crop, the render-test
    scenes; DLSS, OptiX/OIDN and adaptive stop off; 16–64 samples to `.hdr`.
  - Compare bytes first, then MSE and a FLIP map when they differ.
  - `--update` writes new references staged, then swaps them. Keep them out of git, or few.
- **Risks:** it needs determinism, so prove twice-same first; texture residency must not lower levels
  mid-run. A driver update can change bits: fall back to a tiny MSE tolerance and regenerate.
- **Difficulty:** Easy — a script over the headless renderer; the work is picking scenes and proving
  determinism once.
- **Check:** twice on one exe (bit-identical), then a build with a one-ulp change (fails, with a map).
  Parity is a number the eye can't give, so CLAUDE.md allows it without asking; keep a run to a few
  minutes.

### A standing error-against-reference script — Easy — done 2026-11-06

Done: `scripts/noise-vs-reference.py`. The reference is drawn with a seed of its own (`ptSeed=1`): drawn with the candidates' seed, it shared their first samples and flattered them by about 6% of the MSE at 256 samples. On the four views, Sobol against PCG gave RMSE 0.94–1.13× lower at 4 samples, 1.15–1.45× at 64 and 1.14–1.56× at 256, for 4–6% more time a sample. That is short of the scratch measurement quoted below (1.38× at 4, 1.96× at 64), which was taken on another view. The user's .fvscene scenes are not among its views yet.

One command that gives every sampling change the same honest number: error against a converged
reference at equal time, on the user's own scenes.

- **Falcor:** `Tools/ImageCompare/ImageCompare.cpp` struct `RMSE` is relative MSE,
  (a−b)²/(a²+1e-3), with `generateHeatMap`; `RenderPasses/ErrorMeasurePass/ErrorMeasurePass.cpp`
  measures against a loaded reference each frame, keeps a running average (`mRunningErrorSigma`) and
  writes a CSV.
- **Ours:** done by hand with scripts that aren't kept. `docs/improvements.md`: the light tree on
  1TEST Camera 3, noise 0.0675 → 0.0372 (3.3× fewer samples); Sobol's scratch measurement, RMSE 1.38×
  lower at 4 samples and 1.96× at 64; environment compensation, error 1.45× lower. The 11-02 energy
  audit's `mis_agreement.py` was never committed. `scripts/fv.py` has `capture`, `read_hdr` and
  `region_mean`, but nothing computes relMSE or keeps a reference. The accumulation is RGBA32F, so
  references past 4096 samples don't plateau.
- **Where it pays:** each sampling decision still open: a full ReSTIR revival (it must beat plain NEE
  at equal time on 7TEST and 1TEST, judged for sparkle on bark and leather crops), the light tree's
  cut, guiding, hair or walk roulette. Read from the docs.
- **Change:** `scripts/noise-vs-reference.py` over `fv.py`:
  - a cached high-sample reference `.hdr` per scene, camera and settings hash;
  - the candidate at 4, 16, 64 and 256 samples, adaptive stop and DLSS off;
  - relMSE per frame and per named crop, ms a sample, time to the reference's noise; a CSV and heat
    maps.
- **Risks:** a reference takes minutes a view: cache it, and ask before building new ones. Fireflies
  rule relMSE: report it with the indirect clamp on and with a clamped variant, as the Sobol
  measurement did. Timings need an idle GPU.
- **Difficulty:** Easy — a script on `capture` and `read_hdr`; no renderer change.
- **Check:** ask first (minutes a run). `ptSampler` 0 against 1 at a known view should give back the
  documented 1.4–2× within noise.

### NEE-only and BSDF-only switches, and a test that they agree with MIS — Moderate — done 2026-11-08

Done; see improvements.md's Done table. `ptEstimator` (0 MIS, 1 light samples alone, 2 BSDF rays alone) changes the weights at every MIS site through two functions in `shaders/light_pick.h.slang`. A direction only one technique reaches stays that technique's in every mode, which is Falcor's rule. At 0 the image is bit-identical to before (the golden gate's four views). `tests/render/estimator_agreement.py` renders a dome with a bright window (the compensated table), an emissive panel, 40 small emitters, a sized point light and a sun-sized directional light, with the light tree and with the table by power, 8 seeds of 1,024 samples per mode, at 192x192.

The modes agree, so no light pdf is wrong in this scene:

| | MIS | Light alone | BSDF alone |
|---|---|---|---|
| Light tree | 1.05670 | 1.05672 | 1.05665 |
| Table by power | 1.05672 | 1.05676 | 1.05664 |

That is within 0.01%, every pair under 0.4 standard errors, quadrants included. The test resolves about 0.4% between light alone and BSDF alone, and about 0.06% for MIS.

Its first run failed, and showed what it can find. BSDF alone came out 2-17% dark: 17% on the sun, 11% on the point light, 6% on the panel, less on large lights. Light alone came out 0-2% dark. The cause was the firefly clamp, cutting each technique's rare bright samples. `--ptFireflyClamp 0` hadn't turned it off: the renderer set it again from the dome once the dome loaded (`calibrateFireflyClamp`). That is fixed (renderer 3ff26d9): a command line's clamp now holds, and the test asks for 0. The same clamp, calibrated from that dome, cut MIS's image by 1.2%. That is the indirect clamp working as designed, not a pdf error.

The planted 2% error the check asks for is in the unit test, on the shader's own weights compiled as C++: `LightPick.LightSamplesAloneBsdfRaysAloneAndBothGiveOneIrradiance`, light alone 1/1.02 and BSDF alone 1.

The one check that finds a light pdf wrong the same way in every mode, an error that biases every
image unseen.

- **Falcor:** `RenderPasses/PathTracer/StaticParams.slang` `kUseBSDFSampling`, `kUseNEE`, `kUseMIS`.
  `PathTracer.slang` `handleHit`'s `computeEmissive` counts a BSDF hit's emission only where NEE
  didn't (primary hit, NEE off, MIS on, or not light-sampled); `handleMiss` does the same for the
  environment.
- **Ours:** no such switch. The 11-02 energy audit says weighting-only agreement "cannot see a pdf bug
  every mode shares". An ad hoc BSDF-only reference (`docs/improvements.md`) found the full
  environment table 0.22% bright. The MIS sites: `computeEnvHitMisWeight`,
  `computeSkySunHitMisWeight`, `computeEmitterHitMisWeight` (`shaders/pathtrace_functions.h.slang`),
  sized lights, the light tree's climb.
- **Where it pays:** every light pdf the scenes lean on: 1TEST's light tree (65 emitters, a cut of 64;
  per improvements.md), 7TEST's emissive materials (39, the first reader's count), 6TEST's
  compensated dome table, the sun disc, sized lights. No such bias is known.
- **Change:**
  - A debug parameter `ptEstimator` (mis, nee, bsdf). `nee` drops a BSDF hit's emission where a light
    sample could have reached it, keeping primary hits, delta lobes and unsamplable lights, as
    Falcor's rule; `bsdf` samples delta lights only.
  - One render test (an emissive quad, an environment, a sized light, 40 emitters): the three means
    agree within 3 sigma at 8k samples.
- **Risks:** each special case must match its MIS twin exactly (null-event glass, the diffuse exit,
  the sun's disc, lights seen by camera rays), or a false alarm follows. Point and spot lights compare
  NEE against MIS only, as BSDF-only can't see them.
- **Difficulty:** Moderate — debug-only, but it touches every MIS site, with a rule per light kind.
- **Check:** the render test, run by request. A planted 2% pdf error on a scratch build should split
  NEE from BSDF by about 2%.

### FLIP maps for image pairs with the same noise — Easy

A perceptual difference map that shows where to look on an A/B whose two sides share their noise: a
refactor's before and after, or two converged or denoised stills.

- **Falcor:** `RenderPasses/FLIPPass/FLIPPass.cs.slang`: LDR-FLIP (colour and edge differences at a
  viewing distance from `gMonitorDistance` and the monitor's size) and HDR-FLIP over exposures
  (`gStartExposure`, `gNumExposures`); `flip.hlsli` is NVlabs' FLIP, BSD-3; `FLIPPass.cpp` pools mean,
  min and max.
- **Ours:** `scripts/baseline-gate.py` `pooled_difference` takes the mean absolute difference per
  channel over 96×54 cells (0.3/255), as `scripts/fv.py` `pooled` does. At 2560×1440 a cell is
  about 27×27 pixels, so pores, micro-relief, flakes, woven gaps and strands average out. The gate
  reads the harness's JPEG frames (`scripts/pipeline-baseline.py` `save_frame`: `rtx-still.jpg`,
  `rtx-moving.jpg`), not `.hdr`.
- **Where it pays:** fine structure the pooled mean misses: 1TEST Camera 3 and 10TEST face close-ups
  (relief, pores, lashes), Iray flakes, woven sheer, strand hair; DLSS-RR or the OptiX/OIDN hand-off
  against a converged still. Read from code.
- **Change:**
  - Add NVlabs' `flip-evaluator` Python package to scripts.
  - Run HDR-FLIP on the bit-exact gate's `.hdr` pairs when bytes differ; write the map PNG beside the
    run.
  - For `baseline-gate.py`, HDR-FLIP needs a `render.capture` at the still step; on JPEGs it is
    LDR-FLIP, which also sees block artefacts. Keep the pooled gate as is.
- **Risks:** FLIP counts uncorrelated Monte Carlo noise as difference: two stills sampled differently
  light up the whole map, which is why the coarse pooling exists. It doesn't replace "the same within
  noise". A pip dependency; `tests/render` stays stdlib-only. The harness runs only when asked, so
  the gate's half pays only then.
- **Difficulty:** Easy — a script change and a package; no renderer code.
- **Check:** offer it: two identical runs give FLIP about 0; a same-seed pair with skin micro-relief
  off lights the face while the pooled number barely moves.

### Mitsuba 3 twins of a few test scenes — Moderate

Ground truth that shares none of our code's assumptions. The first question: is the skin walk's small
residual ours or physics?

- **Falcor:** `plugins/importers/MitsubaImporter/MitsubaImporter.cpp` (`setMicrofacetProperties`
  takes roughness = sqrt(alpha)) and `plugins/importers/PBRTImporter` load reference scenes. The
  bridge slips: PBRT `getRoughness` sums the two roughnesses, plastic loses its coat, and Mitsuba's
  `distribution` is ignored as GGX.
- **Ours:** every accuracy check is a self-reference: analytic ratios in `tests/render`
  (`skin_furnace.py`, `volume_transmittance.py`), and the 11-02 energy audit's switch agreement and
  Chandrasekhar's H-function. It left a ~0.5–1.5% residual, blue largest: the refraction entry reads
  0.944/0.880/0.850 of A against the H-function's 0.949/0.887/0.863 (audit renders).
- **Where it pays:** the skin residual; rough glass (93 refractive materials in the club, by the first
  reader's count); 7TEST's car; the dome's sampling and orientation (6TEST); MIS on emissive panels.
- **Change:** `tests/render/mitsuba_twin.py` writes the render tests' scenes (`box_faces`,
  `make_gltf`) as Mitsuba 3 dicts too (`mi.load_dict`, pip):
  - the skin slab, thick enough to act as a half-space, with an index-matched and an IOR 1.4 boundary
    (the H-function is exact only for the first);
  - rough dielectric and conductor spheres under one rectangular emitter, with `distribution='ggx'`
    (Mitsuba defaults to Beckmann);
  - a diffuse sphere under the HDR dome.

  Map as Falcor's importer in reverse (alpha = our roughness squared), a box `rfilter`, matching
  `fov_axis`, linear EXR; compare region means within noise.
- **Risks:** mapping mistakes look like bias: one- or two-sided surfaces, glTF's per-crossing tint
  (`specular_transmittance` can carry it), candela point lights (use area emitters), metals given only
  F0 (no unique eta and k). Our clearcoat isn't `roughplastic`; pbrt-v4's `coateddiffuse` is the exact
  layered reference. Mitsuba stays offline.
- **Difficulty:** Moderate — units, colour space and the material mapping, not the renders.
- **Check:** a render test, offered; its first result is one number per channel for the slab.

### A GPU test fixture in the gtest suite — Moderate

Unit tests that run the production Slang headers on the GPU, through the real compiler, against their
C++ twins; later, the real texture backend under the residency oracle.

- **Falcor:** `Falcor/Testing/UnitTest.h` `GPUUnitTestContext` and `GPU_TEST`: about 60 tests under
  `Tools/FalcorTest/Tests` run shader code and check it on the host, e.g.
  `Scene/Material/HairChiang16Tests` (a white furnace).
- **Ours:** `tests/README.md`: "The unit tests never render." No test creates a device. Shader headers
  (`light_tree.h.slang`, `hit_signal.h.slang` and others) are tested through a C++ compile, which
  skips Slang codegen, GPU math and wave ops. `VulkanGpuBackend` (`scene_residency_vk.cpp`) isn't in
  the test build. A precedent: `src/tools/fv_cloth_bench.cpp` makes its own `nvvk::Context`, compiles
  Slang with the renderer's flags (`compile_slang`), dispatches and reads back.
- **Where it pays:** insurance; no Slang build is recorded disagreeing with its C++ twin. It covers
  what only the GPU does: FMA contraction, approximate transcendentals, half packing of DLSS
  inputs, the adaptive stop's warp vote. Phase 2 reaches the code behind the 11-04 lost device.
  Judgement.
- **Change:**
  - Phase 1: one context per process, made as the cloth bench makes it; a `.slang` file under
    `tests/gpu/` includes the production header and takes buffers by device address. First: the light
    tree's walk and climb against C++ within a tolerance, then Sobol bit-exact.
  - Phase 2: `VulkanGpuBackend` driven by the fake host's scripts, checked by `ResidencyOracle` with
    validation on.
- **Risks:** the suite then touches the GPU the user games on: its own executable, off by default in
  `pnpm renderer:test`, small bounded dispatches. Each function needs a tolerance.
- **Difficulty:** Moderate, the easy end given the bench — device and compile plumbing in a test
  binary. Phase 2 is Hard: a frame clock, the uploader and queues outside the app.
- **Check:** a doubled-index dispatch reads back; a wrong constant fails; with no device the suite
  passes through `GTEST_SKIP`.

### Scene B after scene A renders as B alone — Easy

A render test for state the renderer carries from one scene the user opens into the next.

- **Falcor:** `tests/image_tests/renderpasses/test_PathTracerReload.py` renders `cornell_box.pyscene`,
  loads `nested_dielectrics.pyscene` in the same process and renders again.
- **Ours:** each `tests/render/*.py` starts a fresh exe on one scene. The host side of `scene.clear`
  is covered (`tests/test_fv_host.cpp` `ASceneFileOpeningIsOneStep`), the residency by
  `IncrementalEqualsFresh` (`test_retained_residency.cpp`, `test_retained_fuzz.cpp`). Untested is the
  path tracer's GPU state: the variant picked from the scene's features (`variantMacros`),
  environment and sky tables, adaptive-stop and hit-signal images, DLSS-RR and OptiX history. Some of
  it resets per accumulation: `probeCameraMedium` runs on every `frameCount` 0.
- **Where it pays:** insurance against a bug class nobody has seen. The stale TLAS and the late
  emissive textures were leftovers within one scene during live edits, not across a swap; no swap leak
  is recorded. Candidates: A's variant drawing B, A's dome tables lighting B's sky, DLSS ghosting A
  into B's first frames, B's mips lowered while A's images sit in grace. Judgement.
- **Change:** `tests/render/scene_swap.py` on `fv.Session`: load A (emitters, a volume, an HDR dome),
  render, `scene.clear`, load B; wait for the `render` draw-ready signal and for textures to settle;
  capture a raw still at a fixed sample count. A second session loads only B. Compare region means
  within Monte Carlo noise, then the first DLSS frames.
- **Risks:** never bit-exact: slots are retired and retaken with holes (the renderer's
  `docs/developer.md`), so traversal order differs, the any-hit draws in that order, and `alphaHashU`
  keys on `renderNodeID`. Lower mips after A are a real finding; label them as one.
- **Difficulty:** Easy — a script over the Session API; the care is waiting for residency and cooks.
- **Check:** a render test, run by request; on failure it prints the region and the difference.

## Scene, memory and load

Falcor's scene builder does its work at load to make a scene smaller and quicker to trace: it drops textures that hold one value, shares meshes between copies, compacts every BVH it can and packs vertex data. Most of what we can take from it is memory and load time, which pays in the user's squeezed scenes and in "full scene" products. Little of it changes the look. Four texture-footprint ideas were dropped because every hit already reads mip 0.

### Constant textures shrink to one block — Easy — done 2026-11-06

A map that holds one value everywhere gives back its whole size with nothing visible lost: about 22 MB per 4K BC7 map, and that much less to upload at load.

- **Falcor:** `Falcor/Scene/Material/MaterialSystem.cpp` `MaterialSystem::optimizeMaterials` runs `TextureAnalyzer::analyze` (`Falcor/Utils/Image/TextureAnalyzer.h`) over every material texture. `Falcor/Scene/Material/BasicMaterial.cpp` `BasicMaterial::optimizeTexture` drops a constant one and moves its value into the parameter. A constant normal map only gets a warning.
- **Ours:** `src-tauri/src/texcache.rs` `GreyMap::of` finds which channels vary, but only to pick BC4. A constant map keeps its full chain, and `src/gltf_image_loader.cpp` `loadKtx` uploads every level.
- **Where it pays:** measured in the user's cache by level 0's zstd ratio: 26 of 1709 files are one repeated block (22 at 4K, 4 at 2K), 424 MiB when resident. 8 more are probably near-constant. Not checked against the test scenes. Memory binds only in a squeezed scene, where `rs::planToFit` lowers these as if they lost detail. Elsewhere the gain is load time.
- **Change:** in `loadKtx`, for images 64 or larger whose level 0 compresses to under 1/1000 of raw (read from the KTX level index, so ordinary maps cost nothing):
  - Level 0 must be one block repeated, and level 2 must be the same block. A pattern repeating every 4 texels or less averages to a constant by level 2, so its blocks differ. A constant keeps one block all the way down. No BC decoder is needed, and flat BC5 normal maps pass too.
  - Keep that block as a one-level 4x4 image. This reaches the existing cache, which docs/scene-memory-plan.md won't recook.
- **Risks:** a failed check keeps the image whole. `rs::ImageFit` and the hit signal see a 4x4 image with nothing to lower, so test that.
- **Difficulty:** Easy — a byte compare at load, no shader change.
- **Check:** unit tests: a constant KTX shrinks, a 4-texel checker stays whole. The `[memory]` line's images MB on a scene that uses one. By eye: no change.

### Fast-build rebuilds while a mesh is reshaped — Easy — measured and rejected 2026-11-08

Built and measured, then taken out at the result: see improvements.md's Checked and rejected table. The build was as planned, plus a rest step:
- `eAccelPreferFastBuild` for a rebuild in `refit` while a mesh moves (`blasFastRebuild`);
- once nothing had moved the prim for `settleQuietFrames`, one more build for tracing, kept from restarting a still.

Measured on 7TEST at 1920x1080 with the user's settings: the head of the figure wearing FE Elegant Wave (25 M drawn vertices) turned, the moving view, with every refit made a rebuild (`blasRefitsBeforeRebuild 1`). One session, two probes:

| | Retained sync (GPU) | Path trace |
|---|---|---|
| Refits only | 7.9 ms | 9.24 ms |
| Rebuilds for tracing | 24.2 and 24.8 ms | 9.28 and 9.26 ms |
| Rebuilds for speed | 23.6 and 23.9 ms | 9.19 and 9.99 ms |

So the figure's whole rebuild is about 16 ms of GPU time, not the 0.45 s the plan read from a comment (now corrected). A fast build saves 0.5-0.9 ms of it, on a frame that comes only when the hair has moved far from its built shape. Its trace cost didn't show clearly either way.

The rebuild a big strand hair takes once it moves far from its built shape, about 0.45 s, could get shorter, so a drape or a falling hair hitches less.

- **Falcor:** `Falcor/Scene/Scene.cpp` `Scene::preparePrebuildInfo` sets `PreferFastBuild` on every BLAS with dynamic geometry, and leaves `PreferFastTrace` commented out as scene-dependent.
- **Ours:** `src/scene_residency_vk_util.cpp` `vkAccelBuildFlags` maps only fast-trace, update and compaction. `src/scene_residency.cpp` `Residency::refit` rebuilds an outgrown prim with `eAccelPreferFastTrace | eAccelAllowUpdate`. Outgrown means `reshapedFar`: on average more than 2% of its size from the built shape. No doc says a fast build was tried.
- **Where it pays:** mainly the big strand-hair rebuild: 0.45 s for FE Elegant Wave's 25M drawn points, per the comment above `reshapedFar` (read from code, not seen running). Live cloth garments are small and already build cheaply. A fast build is commonly about twice as quick (judgement, not measured here). BVH quality may matter less than assumed. A 45° bone drag found nothing to win from rebuilding (docs/improvements.md), and a refit and a rebuilt BLAS traced the still in 63.9 and 63.8 ms (docs/pathtracer-perf-audit.md, measured).
- **Change:** add `eAccelPreferFastBuild` for `reshapedFar` rebuilds of a mesh edited within the last few syncs. Rebuild for fast trace once quiet, and only if a trace cost shows.
- **Risks:** the fast-built BVH traces somewhat slower until its next rebuild, and moving frames are trace-bound. A fast-trace rebuild once quiet costs one more build before the still.
- **Difficulty:** Easy — one build flag and a condition in `refit`.
- **Check:** a timing, which the eye can't judge: one `reshapedFar` rebuild of the large hair, fast-build against fast-trace, and the trace ms of the frames after it, on an idle GPU.

### Identical props share one mesh and BLAS — Moderate — done 2026-11-06

Done (renderer dfe7037); see improvements.md's Done table. Checking the club found that the club is itself a figure, and most of its props hang from its walls, which are bones, so they load as items of it. The rule therefore takes plain items too (not a wear's, nothing to fit). On the club, 103 of the 117 extra copies now share: 2.18M of the 3.52M triangles drawn. The other 14 differ in the scene, for example eight artworks with eight pictures. Surface edits were never per copy: copies alike already shared their materials. The contact sets the physics reads met every copy where the first stood, and now take nodes.

A "full scene" product of repeated lamps, sofas and candles would build, store and trace each prop once. On the night club that is two thirds of its prop geometry: about 170 MB of GPU memory, plus system RAM.

- **Falcor:** `plugins/importers/AssimpImporter/AssimpImporter.cpp` loads with `aiProcessPreset_TargetRealtime_MaxQuality`, which includes `aiProcess_FindInstances`. `Falcor/Scene/SceneBuilder.cpp` `SceneBuilder::createMeshGroups` then gives each shared mesh one BLAS, and `Falcor/Scene/Scene.cpp` `Scene::fillInstanceDesc` makes a TLAS instance per copy.
- **Ours:** `figure/dson/figure_loader.cpp` builds a mesh per geometry of each node, copies included. Only DAZ instance nodes (`isDazInstance`) share a mesh. `src/fv_figure_feed.cpp` `FigureFeed::sync` already gives those one record with per-instance materials (`rs::MeshPart::materials`).
- **Where it pays:** 1TEST's `STZ_Night_club_2(Full_Scene).duf`, counted from the file: 158 geometry references to 41 geometries. The 117 extra copies (22 ceiling lights, 12 candles...) are 1.12M of the 1.71M polygons drawn, and every copy's overrides are equal. 2.2M triangles at 44 drawn plus 32 compacted BVH bytes each comes to 170 MB (offline estimate). Load time probably gains little, since copies already build in parallel. Casino, Santorini and the apartment repeat nothing.
- **Change:** key a node's mesh by `earlyMeshKey`. Reuse an earlier node's mesh only when neither has a skin binding, morphs or its own mesh settings (graft, rigidity, smoothing, shell), and their lowered materials match. The node then takes the DAZ-instance path.
- **Risks:** `partMaterials` is per mesh, so a Surface edit to one copy changes them all. Either un-share on edit or key by node, and keep picks per node. A morph dial on one copy splits it off. Emitters still work: `Residency::syncEmissive` reads each instance's transform.
- **Difficulty:** Moderate — the load path, the feed's per-mesh tables, and edits that split a shared mesh.
- **Check:** unit test: two nodes on one geometry give one mesh record and two TLAS rows, and an edit to one changes only it. Then the `[memory]` line and open-to-"Loaded" on 1TEST.

### EXR domes with NaN, Inf or negative texels — Easy — done 2026-11-11

Built in `loadEnvImage`'s EXR branch (`src/env_texels.hpp`), not `createEnvironmentAccel`: the sun
finder reads the pixels before HdrIbl does, and one NaN stops it finding the sun too. +Inf becomes
65504 (half float's largest) rather than the largest float, which shading would overflow.

Insurance: one bad texel in an EXR dome would stop the dome lighting the scene. A guard at load keeps the dome working and logs what it replaced.

- **Falcor:** `Falcor/Utils/Image/TextureAnalyzer.h` `Result::RangeFlags` (Pos, Neg, Inf, NaN), with `isInf`, `isNaN` and `isNeg`, reports such values before they reach sampling.
- **Ours:** `src/env_image_loader.cpp` `loadEnvImage` passes the decoded EXR (tinyexr) or HDR (stbi) floats straight on. `native/nvpro_core2/nvvk/hdr_ibl.cpp` `createEnvironmentAccel` feeds them into `std::max` chains and the alias table with no check, and `std::max` lets NaN through. `shaders/gltf_pathtrace.slang` already drops a non-finite sample before accumulation and DLSS, so NaN doesn't spread through frames. The real failure: one NaN or Inf texel makes the importance integral, every texel's pdf and `m_average` non-finite. Every environment light sample is then dropped and the dome lights nothing. Negative texels give negative importance.
- **Where it pays:** no current scene. Every sample scene's dome, 6TEST and 7TEST included, is one of three 2K .hdr files in `samples/hdri`. Those are RGBE, which can't encode NaN, Inf or negatives. Only an EXR dome can.
- **Change:** fold the guard into `createEnvironmentAccel`'s existing per-texel loop. The pixels are mutable there and are uploaded as the dome texture afterwards. NaN or negative becomes 0, and +Inf becomes the largest finite float. Log the count. There is no extra pass over an 8K dome.
- **Risks:** replacing Inf changes such a dome's energy, which was undefined anyway.
- **Difficulty:** Easy — a few lines in a loop that already runs.
- **Check:** unit test on a tiny float image with NaN, Inf and negative texels: the texels come out finite and non-negative, the integral is finite, and the count is logged.

### The hit signal measures a slanted surface by its narrow side — Easy

Near the memory budget, floors, carpets and tabletops seen at a slant would stop being among the first textures to give way, and would keep their detail toward the horizon.

- **Falcor:** `Falcor/Rendering/Materials/TexLODHelpers.slang` `computeAnisotropicEllipseAxes` cuts the ray cone by the triangle's plane. The minor axis is the cone's width and the major is 1/cos longer. `Falcor/Scene/Material/TextureSampler.slang` `StochasticTextureSampler` takes its mip level from the minor axis, capped by `maxAnisotropy`. It is defined but unused in Falcor.
- **Ours:** `shaders/gltf_pathtrace.slang` counts first hits with `hitSignalBin(worldFoot * hit.texelDensity)`, and `rayConeWorldFootprint` (`shaders/pathtrace_functions.h.slang`) divides the cone's width by |N·V|. A floor at N·V = 0.1 reports a footprint 10x wider. `hitSignalBin` (`shaders/hit_signal.h.slang`) reads that as a long edge about three bins (8x) smaller than mip-0 sampling shows across the narrow side. The counts drive `ImageFit::weight` and `Residency::followHits` once less than a quarter of the budget is free. Sampling is mip 0 everywhere (`texGradScale` 0), so this count is the only reader of the stretched width.
- **Where it pays:** near the budget only: the heavyScene apartment, or 7TEST Casino Strip with a dressed figure. Read from code, not seen running. The size is unmeasured.
- **Change:** at the counting site, `hitSignalBin(worldFoot * max(abs(dot(hit.geonrm, -ray.Direction)), 1.0/16.0) * hit.texelDensity)`. That is the cone's own width, with a 16:1 cap like hardware anisotropic filtering. Sampling stays as it is.
- **Risks:** slanted surfaces ask for more memory, so something else gives way first. The face still goes last. Residency baselines and bin-counting tests on slanted geometry move. A texture's own tiling is still not in the footprint.
- **Difficulty:** Easy — one expression, on a path that counts one pixel in sixteen, and only near full memory.
- **Check:** unit test in `tests/test_hit_signal.cpp`: a plane at N·V = 0.1 bins like a head-on plane at the same cone width, and past 16:1 the cap holds. A near-budget run of `scripts/memory-limit-check.py` only if asked.

### NO_DUPLICATE_ANY_HIT only where any-hit needs it — Easy — measured and rejected 2026-11-08

Measured with the switch the plan asks for (`--blasNoDuplicateAnyHit 0`, the flag off on every geometry), then taken out: see improvements.md's Checked and rejected table. That is the most the per-prim rule could gain. At 1920x1080 with the user's settings, sessions alternating ABBA, a still's frame at a fixed 4 samples:

| | Flag on | Flag off |
|---|---|---|
| 7TEST still at its camera | 170.2, 170.4 ms | 174.7, 169.3 ms |
| 7TEST moving trace | 8.71, 8.69 ms | 9.41, 8.71 ms |
| 7TEST still after an orbit | 160.2, 153.2 ms | 155.9, 153.0 ms |
| heavyScene still at its camera | 47.81, 47.80 ms | 47.86, 47.82 ms |
| heavyScene moving trace | 3.47, 3.47 ms | 3.54, 3.52 ms |
| heavyScene still after an orbit | 62.82, 62.49 ms | 62.87, 62.83 ms |

The still's mean was the same to two decimals each time. One heavyScene session came up almost black and three times slower, and was run again. A comment at `geometryOf` keeps the result.

Rays through static environment props might get faster if the BVH builder is free to optimise. It may also measure nothing, so it starts as a timing check.

- **Falcor:** `Falcor/Scene/Scene.cpp` `Scene::initGeomDesc` sets only `RtGeometryFlags::Opaque`, from the material. `NoDuplicateAnyHitInvocation` is declared in `Falcor/Core/API/RtAccelerationStructure.h` and never set.
- **Ours:** `src/scene_residency_vk.cpp` `VulkanGpuBackend::geometryOf` sets `VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR` on every geometry. No geometry is opaque: `Residency` builds every prim with `opaque = false`. Opacity is the TLAS instance flag `kInstanceForceOpaque`, from `materialBits` (`src/scene_material_bits.hpp`), and one BLAS can serve instances with different materials. docs/improvements.md already lists the flag, with "low confidence that it costs".
- **Where it pays:** static environment props. These are compacted fast-trace builds, where a builder could split long thin triangles: Casino Strip's streets and facades, Santorini's walls, the apartment. Figures and hair are update builds, where splitting is unlikely, and skin isn't force-opaque. NVIDIA's best-practice advice is to set the flag only where needed (judgement, unmeasured here).
- **Change:**
  - Add a switch that drops the flag everywhere, for a GPU-timing A/B only, since images may differ with it off.
  - If that gains, drop the flag on a prim only when every instance over it is force-opaque. Rebuild the BLAS when a material edit changes that.
- **Risks:** the flag must stay wherever any-hit isn't idempotent. `stochasticOpacityU` advances the seed per candidate, and `shadowCrossSurface` multiplies transmission. `dlssTraceSkipThinGlass` only commits on opaque materials, which is safe. The driver may not split these meshes at all.
- **Difficulty:** Easy — a switch to measure; shipping the per-prim rule is a small Moderate.
- **Check:** path-trace GPU time on 7TEST and heavyScene, flag on and off, best of rounds on an idle GPU. The eye can't judge a timing. Ask first if it needs the harness.

### Compact the BLASes that are refitted too — Moderate — measured 2026-11-08, built 2026-11-09

*Built 2026-11-09* at the user's pick (`blasCompactDeforming`, on). A deformed prim's BLAS is built with update and compaction; once its size is known the compacted copy takes its place. The copy keeps the build data and the micromap link, and is refitted where the original was (`VulkanGpuBackend::compactBlas`). Each build of one (a reshape, `blasRefitsBeforeRebuild`, a wake) compacts in its turn. Settling still builds a quiet mesh static and compacted, the smaller of the two. Its estimate of what that frees now starts from the compacted copy (`kCompactedRefittableBlasShare` 0.87). Checked on the GPU: Mirel with Noki's hair under the validation layers, the posed figure's 13 BLASes 39.8 to 34.8 MB (87%), then refitted through three poses, no validation error. A compacted copy refits as fast as the original (0.263 against 0.264 ms a frame). The wake by refit was not built: a settled mesh still wakes by a build. The rest of the improvements.md entry has the numbers.

Measured with a temporary switch, since taken out: every updatable build (posed figures, hair) also asked for its compacted size, and none was compacted. Asking for compaction doesn't enlarge the build. At 1920x1080:

| Scene | Updatable BLASes | Built | Compacted |
|---|---|---|---|
| nativeTest | 24 | 133 MB | 116 MB (87%), 17 MB back |
| 1TEST | 80 | 1,083 MB | 933 MB (86%), 150 MB back |

The hairs compact least: 1TEST's 5.1M-triangle hair went from 307 to 260 MB (85%). Bodies and garments come to 88-89%. That is about 60 B a triangle down to 54. 1TEST came in at its hair's one-piece step, as the app was running beside it, so at full detail its saving would be nearer 200 MB.

So it is a seventh, not the quarter the plan guessed, always on, for a compaction copy after every rebuild and refits of compacted copies. Settling, under pressure, already halves a quiet mesh's BVH.

Posed figures and hair at rest could hold a compacted BVH without waiting for memory pressure, and a settled mesh could wake by a refit instead of a build.

- **Falcor:** `Falcor/Scene/Scene.cpp` `Scene::preparePrebuildInfo` compacts every BLAS not in Rebuild mode, so refit-mode dynamic BLASes get `AllowCompaction` with `AllowUpdate`. `Scene::buildBlas` compacts each one and later refits it in place (`PerformUpdate`).
- **Ours, before:** `src/scene_residency.cpp` `Residency::build` asked for compaction only on static prims. `src/scene_residency_vk.cpp` `VulkanGpuBackend::compactBlas` dropped the build data ("a compacted BLAS is never refitted"). That was our policy, not a measured limit. Under pressure, `Residency::settle` rebuilds a quiet mesh compacted and not updatable, so a wake builds again.
- **Where it pays:** a live BVH is 63 B a triangle. Settling took the scene's BVH from 636 to 317 MB (docs/scene-memory-plan.md, measured on RKS Dejla 9 wearing FE Elegant Wave). How far an updatable BVH compacts is unknown. If it compacts by a quarter, that hair's ~600 MB BVH loses about 150 MB (offline estimate on that guess). A wake by refit would skip a 0.45 s build (read from code).
- **Change:** measure first. Build one deformed prim with update and compaction, and log its compacted size beside its built size. The query pool and `writeCompactedSizes` already exist. If the ratio pays, keep the build data on the compacted copy and refit it in place.
- **Risks:** the Vulkan spec is unclear on updating a compacted copy, so validation has to accept it. DXR calls the copy functionally equivalent, and Falcor does this on Vulkan. An updatable BVH may compact little. Each `reshapedFar` rebuild needs a new compaction copy.
- **Difficulty:** Moderate — easy to measure; shipping changes the refit and settle paths.
- **Check:** the ratio for a live hair and a G9 body in native.log, a number the eye can't see. Validation clean through a refit of the compacted copy. A `tests/test_retained_residency.cpp` case for refit after compaction.

### Octahedral normals and tangents in the vertex streams — Moderate — done 2026-11-08

Done; see improvements.md's Done table. The packing is our own header, `shaders/unit_vector_pack.h.slang`, not `compressUnitVec`, which has no room for a tangent's handedness. A normal is octahedral at 16 bits a side, and a tangent at 16 and 15 with its handedness in the top bit. A reserved code stands for no direction. Every stream that holds them is packed: the meshes' own, the drawers' outputs, the morph's intermediates, a refined mesh's drawn normals (packed as they are gathered) and its tangents, and a ribbon's frames. Positions, morph deltas and a refine's working normals stay in floats. Both changes went in at once, not tangents first. The bit-exact references held: the oracle packs each value at the pass that packs it, so it compares like with like.

Measured 2026-11-08 on 1TEST at 1920x1080 with the user's settings, against the float streams' sessions of the same morning and script:
- Geometry: 3,648 → 3,328 MB (−320 MB, −9%), mostly the three hairs' normals.
- Moving trace: 2.15 ms, against 2.17.
- A still's frame at a fixed 4 samples: 32.4 and 32.0 ms, against 31.9-32.6 and 31.6-32.1.

The first session after the shader change read 7-11% slower, as the driver was still building the new pipeline. Time a shader change on a second, warm session.

About 84 MB less on the heaviest measured scene, roughly 4% of it at rest, and fewer bytes read per hit.

- **Falcor:** `Falcor/Scene/SceneTypes.slang` `PackedStaticVertexData` keeps position and UV in f32. The normal is 3 × f16, and the tangent is `encodeNormal2x16` plus an f16 sign and curve radius: 12 B for the pair. `Falcor/Scene/Animation/Skinning.slang` writes the packed form.
- **Ours:** `shaders/gltf_scene_io.h.slang` `VertexBuffers` holds `float3` normals and `float4` tangents, 28 B a vertex. `skinning.comp.slang`, `vertex_normals.comp.slang` and `vertex_tangents.comp.slang` write full floats, and `shaders/gltf_vertex_access.h.slang` reads three of each per hit. `nvshaders/normal_compress.h.slang` `compressUnitVec` (octahedral in one uint, with a reserved invalid code) exists, but no vertex stream uses it.
- **Where it pays:** octahedral for both, 8 B, is our step past Falcor. On RKS Dejla 9 wearing FE Elegant Wave, from docs/scene-memory-plan.md's table (offline estimate): about 76 MB on the hair and about 8 MB on the G9 body, of 2280 MB at rest. The hair has normals only, about one vertex a triangle, so it saves 8 of its 44 drawn bytes a triangle. It saves more if the base normals used to remake a pose are packed too. A hit reads 24 B instead of 84. That is unmeasured, and a traversal-bound frame may not show it.
- **Change:** tangents first, 16 to 4 B (octahedral with a sign bit). `vertex_tangents.comp.slang` writes them and `getInterpolatedVertexTangent` reads them. Normals next.
- **Risks:** every reader changes: skin, morph, normal and tangent passes, the path tracer, picking, the DLSS guides. A zero normal needs the reserved code. The bit-exact CPU references (`tests/common/skin_reference.hpp`) become tolerance tests. The BLAS reads only positions, so it doesn't change. UVs stay f32, because f16 fails on DAZ UV tiles at 4K.
- **Difficulty:** Moderate — an every-frame layout with many readers.
- **Check:** unit tests: the round trip's largest angle error, and the skin reference within a tolerance. `render.ledger`'s drawn bytes. A look: normal-mapped skin highlights on a face close-up should not change.

### Tangents in the basis normal maps are baked in — Hard — measured 2026-11-10, rejected

Measured as planned (improvements.md, Checked and rejected): on Genesis 9 the angle between our tangents and MikkTSpace's is 0.04 degrees on average by area and 0.56 at the 99th percentile at subdivision 1. Nothing to gain.

Normal maps baked with MikkTSpace (Substance, xNormal) would decode in the basis they were made in. How much that changes on DAZ assets isn't known.

- **Falcor:** `Falcor/Scene/SceneBuilder.cpp` `MikkTSpaceWrapper::generateTangents`, called from `SceneBuilder::processMesh` unless `Flags::UseOriginalTangentSpace` is set. Tangents are per corner, and `mergeDuplicateVertices` then splits vertices where they differ.
- **Ours:** `shaders/vertex_tangents.comp.slang`, like `tinygltf::utils::computeTangents` (`src/tinygltf_utils.hpp`), sums raw, unnormalised UV-triangle tangents per vertex, keeps the last triangle's handedness, then orthogonalises. That isn't MikkTSpace's weighting. MikkTSpace's source isn't in the tree: `tests/CMakeLists.txt` names an include path for it, but `third_party` holds only mdl_sdk. `meshopt_generateTangents` with `meshopt_TangentCompatible` is vendored in `native/nvpro_core2/third_party/meshoptimizer`.
- **Where it pays:** normal-mapped skin and cloth on curved or unevenly mapped areas: the face, lips, cloth folds. A basis mismatch shows as a low-frequency tilt in the highlights. The size is unknown (judgement): Iray's basis isn't known, and vendors tune their maps by eye in Iray.
- **Change:** measure first, with a unit test of the angle between our tangents and `meshopt_TangentCompatible`'s on G9's face. If the gap is large, adopt MikkTSpace's angle-weighted, normalised per-corner weighting without splitting vertices, so only mirror seams differ.
- **Risks:** full MikkTSpace splits vertices at mirror seams, which DAZ's fixed vertex indexing (morphs, skins) can't take. It changes the look of every normal-mapped surface. The CPU and GPU paths must agree.
- **Difficulty:** Hard — a look change everywhere, two implementations kept in step, and seams the vertex layout can't split.
- **Check:** the unit test's angle statistics first. Then a look for the user: the normal-mapped highlights on a face close-up, on the cheeks and lips, before and after.

## Haze, volumes, displacement and strands

Falcor 9.0 has volume, displacement and curve code that its own path tracer mostly doesn't use: no render pass scatters light in a scene volume, and the grid sampler's only caller is a debug view. What we can take is its numerics (tracking against a majorant, bricked grids, a displaced surface's normal) and one cheap idea: reading DAZ displacement maps as shading relief. The haze estimators are ours to write, and none of these has been seen running.

### Haze in the air, lit by the scene's own lights — Moderate — done 2026-11-06

Done: `shaders/haze.h.slang`, `hazeCameraSegment` at the end of `pathTrace`, the Light tab's Haze (a switch, Visibility on a log track from 5 m to 2 km, Glow; protocol 36, saved with the scene, left alone by presets). Two changes to the plan below. The light the scatter point is lit by is drawn at that point, not at one point of the segment: a spot whose cone misses where the light was picked has no chance there, which would have lost the club's beams. The equiangular half aims at a guide instead, a light drawn from a point of the segment, and the mixture's density keeps it unbiased whichever light that is. And the haze fills a sphere round the scene, its lights and the eye, so a miss is hazed too: a beam in front of the night sky shows. Checked: `tests/test_haze.cpp` against the quadrature of a point light's single scattering (0.9 of the mean a sample at 5 cm from the light, 5.7 without the guide); rendered, a point light in 20 m visibility came within 0.1% of the integral from 1 to 26 degrees off it. Cost, haze on, a sample at 384x384: +0.05 ms on Mirel (+2.6%), +0.17 to +0.21 ms on the small glTF models (+30 to 40% of a cheap sample, mostly background). Off, against the call compiled out: within the noise (helmet +4%, Mirel −2%; the GPU was not idle, so not a clean number). The user's first look (7TEST at blue hour): the moving view good, the refined still noisy and blotchy under OptiX. So a still's scatter point now keeps its light from 4 candidates by what each gives the eye, the phase function's 180 to 1 included, and cuts the haze to the firefly clamp (renderer 1122b19); on a night street of 30 lamps and 12 signs that halved the still's relMSE at 256 samples, for 3.52 ms a sample instead of 2.30 in that haze-only scene. Moving frames are as they were. Then "a bit slower than without it": the 4 candidates now share one scoring of the lights and one walk over them, 2.86 ms a sample there (haze off 1.05).

A thin haze lit by every light in the scene: beams from the club's fixtures, halos round the casino's signs. Today only the sun lights the air, and only under the physical sky.

- **Falcor:** no Falcor 9.0 integrator does this. `RenderPasses/PathTracer/PathTracer.slang` uses `HomogeneousVolumeSampler` only for absorption inside material interiors; `Falcor/Rendering/Volumes/GridVolumeSampler.slang` has no caller but `SceneDebugger`. We already have its building blocks: HG, `sampleFreeFlight`, `volumeScatterNEE`.
- **Ours:** `shaders/aerial_perspective.h.slang` `evalAerialPerspective` and one sun shadow ray per camera path at the end of `pathTrace` (`shaders/gltf_pathtrace.slang`). A `KHR_materials_scatter` fog box works only with nothing in it: its rays use `INSTANCE_MASK_WALK`, which skips hair and clothing, and `frontFaceLeavesMedium` ends it at the first front face.
- **Where it pays:** 1TEST, the club (65 emitters, lit by the built-in Studio), and 7TEST, Casino Strip under the night sky (39 glowing materials). Counts from the scene files; not seen.
- **Change:**
  - One density, set as a visibility distance, HG g about 0.7, applied once per camera path where the aerial perspective is.
  - Transmittance on the first segment; one point on it, sampled equiangularly (Kulla and Fajardo 2012, not Falcor) toward a light from `sampleLights(isVolumeSample=true)`, as `volumeScatterNEE` does; one shadow ray.
  - Medium state and bounce loop unchanged. Off by default, a Light-tab control.
- **Risks:** one light sample per pixel among dozens of emitters is noisy; DLSS-RR has no guide for light in the air. One more light pick and shadow ray per pixel.
- **Difficulty:** Moderate — new work every frame, but one estimator at the path's end and one setting.
- **Check:** a C++ unit test of the estimator (as `tests/test_hair_bsdf.cpp` does): a point light in unbounded haze against the closed-form single scatter. A look: 1TEST and 7TEST with haze on, orbiting first. The moving frame's cost: measure it without asking, on an idle GPU.

### DAZ displacement maps as shading relief — Easy — done 2026-11-07

Done: see improvements.md's Done table. A rescan of the library (45,707 .duf files, 1,074 materials with a mapped displacement) found the Iray channels (Displacement Strength, 977; Minimum/Maximum Displacement unset on 972) and DSON's own `displacement` with `displacement_min`/`_max` (97). Built as planned except for one rule: a normal map turns it off whether or not a bump is there too, so 184 materials get it (61 with neither map, 123 under a bump of another image), 347 reuse the bump's image, and 543 with a normal map are left out. The bump's strength goes into the bake where both are summed, so the slot's scale stays 1.

DAZ products put fine relief in Displacement Strength, which we ignore. Baked into the normal map like a bump, it shows in the shading at no frame cost; silhouettes stay flat.

- **Falcor:** `Falcor/Scene/Displacement/DisplacementMapping.slang` `DisplacementData::mapValue` is a physical height, scale × (raw + bias); `computeDisplacedTriangleNormal` shades with the displaced surface's normal.
- **Ours:** `figure/dson` reads no Displacement channel (docs/material-model-plan.md: 716 mapped, outside the plan). `figure/materials/lower.cpp` builds the normal slot from the normal map and `TextureRequest::bumpRel`, height from `bumpHeightInUv`; `src-tauri/src/texcache.rs` turns a height into a normal (`bump_to_normal`) and lays a `BumpLayer` on a normal map.
- **Where it pays:** an offline scan of 17,711 item .duf files: 969 surface instances map it. 47 have neither bump nor normal map, 214 bump only, 213 normal only, 493 both; 45 of 178 map combinations reuse the bump image. The test environments map none. The Night City bodysuit (1TEST and about 15 other samples) already has a bump; two surfaces add seam lines, 2 mm at DAZ's default range: grooves in a close-up.
- **Change:** height (Max − Min Displacement) × Strength in cm, through `bumpHeightInUv`. Then:
  - the bump's own image: nothing;
  - no bump, no normal map: in the bump's place, no cook change;
  - a bump map: a second height, summed with the bump's before `bump_to_normal` (today `BumpLayer` shares one height);
  - a normal map only: off at first.
- **Risks:** double relief where the normal map comes from the same sculpt. Iray displaces vertices, and 967 of 969 surfaces add no subdivision for it, so grooves show sharper here: physical, not parity.
- **Difficulty:** Easy — a lowering rule and a second height in an existing bake; no shader.
- **Check:** gtests in `tests/figure/test_materials_shaders.cpp` per rule; a `texcache.rs` test that the summed height tilts the normal the right way. A look: the bodysuit's seams in 1TEST, close up.

### Uneven haze: thicker near the floor, in drifting patches — Moderate — done 2026-11-07

Done: the Light tab's Haze › Height (a log track, 0.2 to 50 m, its far end even) and Patches (protocol 38), `HazeShape` and `HazeColumn` in `shaders/haze.h.slang`. Changed from the plan below: no ratio tracking and no majorant. The height's part is exact in closed form, integrated along a ray and inverted to draw the scatter distance, so a fog layer at the floor seen from above draws its points inside it. The patches dim the camera's segment by four lookups stratified over its height-weighted depth (an unbiased optical depth, its exponential 0.005% high in the test), and the scatter point takes the density where it lands. Ratio tracking would have multiplied everything seen through the haze by its noise, which DLSS-RR would show while moving. The light's way to the point is dimmed by the height alone, and the patches don't drift: a still could not accumulate them. Checked: `tests/test_haze.cpp`, the height's integral and its inverse against quadrature over seven rays and three heights, the noise's range and smoothness, the drawn distances against their pdf, and a point light's single scattering through a 0.8 m layer with patches against a fine quadrature (within 0.13%). Rendered on the night street: finite, even haze as before to rounding; a still sample 4.59 → 4.94 ms with a height, 5.68 with patches too.

Uniform haze reads as a grey veil; beams read as volume when the density varies. This makes the haze above thicker toward the floor and patchy, with exact transmittance.

- **Falcor:** `Falcor/Rendering/Volumes/GridVolumeSampler.slang` `sampleDistanceDeltaTracking` (scatter on a real collision) and `evalTransmittanceRatioTracking` (Tr ×= max(0, 1 − d/majorant), Russian roulette below 0.1; the max guards against interpolated densities above the majorant), each on its own `TinyUniformSampleGenerator`. `Falcor/Scene/Volume/Grid.slang` `lookupStochasticIndexTex`: one jittered nearest fetch for a trilinear eight, unbiased inside a tracker. Library code; no shipped pass calls it.
- **Ours:** media are homogeneous, sampled analytically (`shaders/pathtrace_functions.h.slang` `sampleFreeFlight`: "no delta tracking and no majorant"). No tracking or majorant code anywhere.
- **Where it pays:** the haze scenes, 1TEST and 7TEST, once the haze exists. Judgement; not seen.
- **Change:** no grid.
  - Density = base × exp(−height/H) × (1 + a × noise(p)), with one global majorant, base × (1 + a) at the floor.
  - Ratio tracking for the camera segment's transmittance and the haze shadow ray's. At about 200 m visibility that is a fraction of a lookup per segment.
  - Keep the haze's equiangular point and weigh it by ratio-tracked transmittance; don't mix it with delta tracking.
- **Risks:** our own chromatic lesson (`sampleFreeFlight`'s comment: one majorant pushed per-collision albedo toward 1): keep the density grey with an RGB albedo, as Falcor's grid volume does, or track per channel. The noise costs ALU per lookup.
- **Difficulty:** Moderate — new numerics on the every-frame path, but on two segments only.
- **Check:** unit tests: ratio tracking of a constant density against exp(−σd) and of the height profile against its closed form; a histogram of delta-tracked distances against the pdf. A look in 1TEST, beside uniform haze.

### Hair memory rung: strand segments in one piece — Moderate — done 2026-11-08

Done; see improvements.md's Done table. Every segment goes to one piece at once (`Lines::pieces`, `WearQuality::strandPieces`), not a share and not by straightness. Our second piece's point lies on the chord, so a curved run gains from it as much as a straight one, and one piece draws the same shape. Timed 2026-11-08 at 1080p, forced one piece against two: a hair framed close (nativeTest) traced 22% slower moving and 7-27% slower in a still, for half its geometry (384 → 192 MB). The wider views of 1TEST and 10TEST were 0-4% slower, for 1.2 GB and 192 MB back. Only a scene past memory pays it, and the fit lowers first what rays reach least.

When a scene doesn't fit the card's memory, strand hair today loses strands. Drawing its segments in one piece instead of two gives triangles back first, keeping every strand, at some cost in trace time.

- **Falcor:** `Falcor/Scene/Curves/CurveTessellation.cpp` `optimizeStrandGeometry` drops duplicate points, re-samples each strand on a natural cubic spline and keeps one point in every `keepOneEveryXVerticesPerStrand`, uniformly. Choosing by straightness would be our own design.
- **Ours:** `figure/mesh/mesh_build.cpp` `strandRibbons` draws every segment in `kPieces` = 2, the inner point on the chord (stencil weights 1 − t, t); `thinLines` and `Lines::keep` thin by strand share. docs/scene-memory-plan.md step 9 left this out ("no piece-per-strand rung").
- **Where it pays:** scenes past memory. FE Elegant Wave's .dsf: 10,359 guides × 80 points, median joint turn 4.7°, 53% of joints under 5°. Its straight runs (both joints under about 5°) in one piece remove about a quarter of its triangles: about 0.35–0.39 GB of 1550 MB being edited, 0.24 GB of 971 settled (offline estimate). Every segment in one piece halves them, down to the half-strands rung's count (read from code).
- **Change:** a per-hair switch to one piece in `strandRibbons`, for all segments or a share, as a rung before strand thinning. The inner point is on the chord, so the centre line doesn't move. Falcor's way (drop points, spline the rest) saves the same and moves the curve up to about 0.2 mm.
- **Risks:** looser boxes trace slower: two pieces took the still from 57.7 to 49.0 ms and the moving trace from 18.6 to 15.3 (measured 2026-10-29, the `kPieces` comment). A share costs part of that, unmeasured.
- **Difficulty:** Moderate — the switch is small; wiring it into the rungs and their order isn't.
- **Check:** gtest in `tests/figure/test_hair_strands.cpp`: triangles down by the share, line points unchanged. `render.budget` once wired. Trace cost on an idle GPU: ask first.

### The air as its own medium, so haze reaches every bounce — Hard

The full version of the haze: light bounced off the club floor scatters in it, it shows in mirrors and through glass, and it dims light before it reaches surfaces. The still converges to the whole image, not only the camera segment's share.

- **Falcor:** the design, not an integrator. `Falcor/Rendering/Volumes/GridVolumeSampler.slang` `intersectVolume` clips each ray to the volume's bounds, apart from `PathTracer.slang`'s interior list of surface media. No render pass scatters in it; `RenderPasses/SceneDebugger/SceneDebugger.cs.slang` `evalGridVolumeTransmittance` only multiplies it into debug rays.
- **Ours:** one medium per path (`PathTracerState::volumeMedium`, `shaders/pathtrace_functions.h.slang`) plus `probeCameraMedium`. A scattering medium switches traces to `INSTANCE_MASK_WALK` and ends at the first front face (`frontFaceLeavesMedium`), so fog in today's path state is lost at the first wall or figure.
- **Where it pays:** stills of the haze scenes (1TEST, 7TEST), most where light bounces through the haze. Judgement; not seen.
- **Change:**
  - A second, scene-wide homogeneous air medium beside `pt.volumeMedium`, used outside a walk.
  - Each segment draws an analytic free flight in the air, clipped to its hit; a scatter does a phase sample and NEE.
  - Traces keep the full mask; shadow rays multiply in the air's transmittance (`shadowMediumTransmittance`). A walk that exits a skin leaves the path in the air.
- **Risks:** every segment and every shadow ray pays the air, with more noise. The walk's flags (`exitedVolumeWalk`, `walkOwnsSky`, `walkOwnsDirect`) and the camera probe must be designed with it. DLSS-RR as for the haze. Build the camera-segment haze first, and this only if the still visibly lacks the bounced haze.
- **Difficulty:** Hard — path state, the bounce loop and both shadow-ray paths change on the every-frame path.
- **Check:** unit-test the free flight against exp(−σd). A render test that hair and clothing stay visible inside the air, beside `tests/render/volume_scatter_punctual.py`: offer it.

### Displacement as real geometry — Hard

Displacement that moves the surface, so relief shows on silhouettes and casts its own shadows. It pays on coarse relief (stone, knit, cobbles) in products outside the user's scenes.

- **Falcor:** `Falcor/Scene/Displacement/DisplacementMapping.slang` `calcDisplacementIntersection`: each triangle is a procedural prism, pushed out and in along its normals by the shell's min and max (`getShellMinMax`, from min/max mips), with bilinear-patch sides (`rayBilinearPatchIntersectionTest`), then `traceHeightMapEstimated` (at most 32 height samples). `DisplacementUpdate.cs.slang` remakes a box per triangle on the GPU, so skinned meshes refit.
- **Ours:** no displacement map read; triangle BLASes only (`src/scene_residency_vk.cpp`). The soft flesh's offsets (`RetainedScene::setMeshDisplacement`) are per cage vertex, added before subdivision; only unrefined meshes take them per drawn vertex.
- **Where it pays:** near nothing in the test scenes: the four environments map no displacement, and the bodysuit's seam lines, about 5 texels wide in 3,500, fall between vertices at subdivision 2. That is also why Iray shows little of such maps: 967 of 969 library surfaces leave SubD Displacement Level unset (offline scan).
- **Change:** Iray's way, not Falcor's. Sample the map once per refined vertex at load, and add it along the posed normal after the refine chain: a new add, not the flesh's stage. Shade with the relief entry's normal. Falcor's shell tracer only for detail finer than the mesh.
- **Risks:** cracks at UV seams, where split vertices sample different texels; the cage tables' normals no longer match; one more pass per moving frame; BLAS bounds need a pad. Falcor's way, on the 4080, is a software intersection per candidate in both trace paths.
- **Difficulty:** Hard — a GPU deform stage on every moving frame, or procedural geometry in both trace paths.
- **Check:** gtests: a refined vertex's height equals the map's, seam copies agree after welding; a stage case in `tests/test_retained_deform.cpp`. A look once a mapped product is in a scene.

### VDB smoke and fog volumes — Hard

Authored smoke, steam and fog banks, stored at a few bits a voxel and traced quickly through empty air. DAZ's library has none, so it pays only if the user brings VDB files.

- **Falcor:** `Falcor/Scene/Volume/GridConverter.h` `NanoVDBToBricksConverter`: 8³ bricks from NanoVDB leaves; min and max over each brick plus a one-voxel halo in an RG16Float range texture with 4 mips; an RGBA8Uint indirection; the atlas per brick in 8 bits or BC4 (`NanoVDBConverterBC4`, the default in `Grid.cpp`); constant bricks store nothing. `Falcor/Rendering/Volumes/GridVolumeSampler.slang` `stepDDA`, `evalTransmittanceRatioTrackingLocalDDA` and `sampleDistanceDeltaTrackingLocalDDA` walk the bricks' majorants at an adapting mip (`kDDAMipStart` 2, up 0.33 a step, down 2 after a collision).
- **Ours:** no volume import, no 3D-texture media.
- **Where it pays:** only with VDB content. None under assets/ (no .vdb or .nvdb, no fog or smoke props), and DAZ Iray loads none. Club smoke in 1TEST or vent steam in 7TEST, from EmberGen or OpenVDB samples.
- **Change:** convert offline from NanoVDB to our own brick file (range mips and an 8-bit atlas, BC4 later), carried by a box prop. Use Falcor's local-majorant tracking inside the haze estimator, on the camera segment only.
- **Risks:** the assets are unknown. 3D textures must enter the GPU-memory budget and residency. DLSS-RR on dense smoke is untested. Converting offline keeps NanoVDB out of the renderer. Keep Falcor's BSD-3 notice if code is borrowed.
- **Difficulty:** Hard — a new asset type through scene, residency and app, plus new numerics in the frame.
- **Check:** converter unit tests (a brick's range bounds every voxel and its halo; each mip is the max and min of its children); ratio tracking through a converted grid against a brute-force march. A look on one smoke asset in 1TEST.

## Light and path reuse (ReSTIR)

Light reuse for the first hit was built on 11-05 and hidden after the user looked at it. On Casino Strip at night it showed no difference and took the moving frame from 30 to 40 ms. The user set the terms for bringing it back: many cheap candidates, a boiling filter so a long history holds, and spatial reuse. Falcor 9's ReSTIR PT module has the last two and more. Every entry pays only on the moving view's DLSS frames, and none of the gains below has been measured.

### Spatial reuse from the neighbours' records, with pairwise weights — Moderate

On the moving view at night, each pixel borrows the lit light samples its neighbours found, filling in Casino Strip's speckled walls. The user made it a condition for reuse's return.

- **Falcor:** `Modules/ReSTIRPathTracing/Shift.slang` `shiftAndMergeReservoirSpatial`: pairwise MIS weighs each neighbour only against the pixel's own sample, 2K target evaluations for K neighbours instead of (K+1)². 3 neighbours within 30 px, normals within 60°, distances within 10% (`ResamplingCommon.slang` `isValidGeometry`).
- **Ours:** `shaders/light_ris.h.slang` `lightReuseMis` weighs this frame's candidates against one record, at the reprojected pixel.
- **Where it pays:** 7TEST's walls are bright speckle on black, most samples hitting a hidden lamp (seen at 32 samples). Its moving view is 14% darker than the still, 23% on the street, as Ray Reconstruction drops sparse samples (measured on an orbit). Denser lit samples should narrow both, in the club (1TEST) too; not measured.
- **Change:** in the compiled-out `USE_LIGHT_RIS` variant, DLSS frames only: read 3 more of last frame's records near the reprojected pixel (about 20 px), rebuild each one's point from its depth and the previous camera, and apply Falcor's weights without a shadow ray per neighbour (biased). Hair, corneas and glass keep their own.
- **Risks:** darker along shadow edges: judge the street's lamps. It spreads lucky samples: keep the cap at 1 or add the duplication map, and reject neighbours by geometry alone. About 3 BSDF evaluations a neighbour. The temporal slice took the trace from 20.9 to 28.2 ms on 7TEST (measured); repeated pick scoring was under 1% of a 1TEST still (11-03), so find where the time went before fixing it.
- **Difficulty:** Moderate — existing code and gtest model; new MIS numerics and a cost per neighbour.
- **Check:** gtest chain with K neighbours: weights sum to one, unbiased. Trace time on an idle GPU. A look, with Light reuse back in the Render tab: Casino Strip at night, orbiting, against Off.

### Bounce light reused by reconnecting at the second hit — Hard

Where most light arrives after a bounce, as in the club, one good bounce sample would light many pixels and frames: less boil on walls and ceilings while moving.

- **Falcor:** `Modules/ReSTIRPathTracing/Shift.slang` `shiftPathReconnection` joins a neighbour's first hit to this pixel's second: two BSDF evaluations, a geometry-term ratio, one visibility ray. The Hybrid shift (`ReSTIRPT.slang` `PopulatePathSegmentData`) allows it only from a rough first lobe (diffuse, or roughness above 0.2) to a second hit at least about 2.8% of the camera distance away (arithmetic from the code), randomized per path against seams.
- **Ours:** no indirect reuse; `eventRoughness` and `pathRoughness` (`shaders/gltf_pathtrace.slang`) feed the gate.
- **Where it pays:** 1TEST, with 72% of its light after a bounce (measured 10-29), and heavyScene's apartment; not Casino Strip, 84% direct.
- **Change:** DLSS frames, indirect light only (Falcor's default reuses direct light too), Hybrid with replay off:
  - the trace writes the second hit (instance, primitive, barycentrics), its incoming light, lobe and direction: about 48 bytes a pixel;
  - a compute pass does temporal reuse and a spatial round of 3 with pairwise MIS; a resolve adds it before DLSS;
  - skin, hair, corneas, glass, a lobe that isn't rough and a second hit in a medium keep their own sample.
- **Risks:** a pass split in the every-frame DLSS variant. Animated figures and live cloth leave the cached light stale: cap M where a hit moved. Separate budgets (`hairBudget`, `glassBudget`, `hairCutDlss`) bias it, as Falcor warns (`RenderPasses/PathTracer/PathTracer.cpp`). Roulette enters the source pdf. The direct slice showed the user no gain for +10 ms.
- **Difficulty:** Hard — the reconnection Jacobian, pairwise MIS, a pass split, GPU work every frame.
- **Check:** gtests on a two-vertex scene (the Jacobian, the gate agreeing both ways, an unbiased chain); a look at the club's walls while orbiting, reuse against off.

### Duplication map: shorten the history only where a sample was copied — Moderate

The boiling filter a long history needs: a record copied to many pixels gets a short history, a unique one keeps its full one.

- **Falcor:** `Modules/ReSTIRPathTracing/ComputeDuplicationMap.cs.slang` counts the pixels in a 17×17 window holding the same sample (at most 288). `ResamplingCommon.slang` `DetermineMCap` caps next frame's M at lerp(20, 1, (count/288)^0.1): 9.2 for one copy, 6.4 for ten, 2.9 for a hundred. Off by default; ReSTIR PT's only boiling filter.
- **Ours:** `shaders/light_ris.h.slang` `lightReuseRecordM` caps every record at `ptLightReuseCap` (1) times this frame's candidates. A hash of kind, index and uv can be a record's ID.
- **Where it pays:** the first try's streaks on 7TEST's walls at history 20 were copies, a bright record taken by each pixel reprojecting to it (seen 11-05). The palm bark and the leather were a lucky sample lingering in its own pixel, which the map misses. At cap 1 there is nothing to lower: it pays once the cap rises toward 20, mostly with spatial reuse.
- **Change:** in the `USE_LIGHT_RIS` variant: an ID a pixel beside the record, a 16×16 compute pass after the trace counting into an R16 image, and next frame `recordM` capped at lerp(cap, 1, rate^0.1) times the candidates (our cap is relative).
- **Risks:** M then depends on what was drawn (bright samples get copied), which the 11-05 lesson forbids: expect a bias toward fresh candidates. One more pass a DLSS frame, unmeasured, beside a 20.9 ms trace.
- **Difficulty:** Moderate — a new pass in the DLSS frame, an ID per record, the cap's bias to model.
- **Check:** gtest in `tests/test_light_ris.cpp`: a record copied to N pixels gets the cap, unique ones keep theirs. A look at 7TEST orbiting at a longer history: no streaks. The mean against the still: ask first.

### Reuse direct light for the diffuse lobe only — Moderate

A lucky reused light sample could no longer plant a lingering highlight on glossy leather: reuse would brighten only the soft diffuse shading, and the highlight would get a fresh sample each frame.

- **Falcor:** `Modules/ReSTIRPathTracing/Shift.slang` `shiftPathReconnection` evaluates a shifted sample through the lobe that found it (`setBSDFIndex`), except next-event light samples, which use every lobe. Splitting direct light by lobe is our extension, not Falcor's.
- **Ours:** the reuse block in `shaders/gltf_pathtrace.slang` weighs candidates and records by `bsdf_diffuse + bsdf_glossy`. `BsdfEvaluateData` (`nvshaders/bsdf_types.h.slang`) already returns the two apart.
- **Where it pays:** the "hard shimmering" the user saw on the club's leather (1TEST: a grain normal map, roughness 0.35). What remained after the 11-05 fix was a lucky sample lingering in its glossy lobe: the held-still DLSS view's frame-to-frame spread +51% at history 4, +22% at 1 (measured headless). Mostly diffuse walls keep nearly all of the reuse gain. The palm bark counts only if its material is glossy (unchecked); metal and wet ground gain nothing.
- **Change:** in the compiled-out temporal slice, both sides of `lightReuseMis` use the target luminance(Le × `bsdf_diffuse` × MIS). The reused sample shades `bsdf_diffuse` only; the frame's kept candidate shades `bsdf_glossy` as plain next-event estimation: one shadow ray when the two are the same sample, two when they differ.
- **Risks:** unbiased in principle (two estimators of disjoint integrands), but MIS against BSDF rays that hit an emitter must stay per lobe. Up to one extra shadow ray a pixel.
- **Difficulty:** Moderate — a small change to existing code, with per-lobe MIS bookkeeping that must be exact.
- **Check:** `LightReuse.AChainOverABumpyGlossyPixelStaysUnbiased` with the split, plus a model of the frame-to-frame spread. A look at 1TEST's sofas, held still and orbiting, reuse against off.

### Show every candidate's share, carry one forward — Moderate

The pixel shows the weighted sum of both reuse candidates instead of a coin toss between them, taking the lit-or-black flicker out of what Ray Reconstruction gets on the night walls.

- **Falcor:** `Modules/ReSTIRPathTracing/SpatialResampling.cs.slang` under `USE_DECOUPLED_SHADING` shows every shifted candidate's contribution times its MIS weight, plus the pixel's own sample's share, while the reservoir still carries one sample forward. Off by default and only with spatial resampling (`ReSTIRPathTracing.cpp`); free there, since every shift has already traced its visibility.
- **Ours:** the temporal slice (`shaders/gltf_pathtrace.slang`) puts this frame's kept candidate and the record in a two-entry reservoir, shades one with one shadow ray and drops the other's estimate.
- **Where it pays:** 7TEST's walls, where a pixel's light is a toss between a lit lamp and a hidden one. On the club's leather a lucky record shows steadily at its MIS weight while it lives: the flicker goes, but its average share doesn't drop, and Ray Reconstruction may still keep it as detail. Read from code, not measured.
- **Change:** in the temporal slice, trace a second shadow ray at the first hit and add both sides, each times its `lightReuseMis` weight and W; select and write the record as now. With spatial reuse, a shadow ray per neighbour shown.
- **Risks:** a shadow ray per extra candidate at every DLSS frame's first hit, on top of the 30 → 40 ms frame the user turned down. Changing what is selected or written breaks the M and W bookkeeping.
- **Difficulty:** Moderate — a small estimator change in tested code, but more rays every DLSS frame.
- **Check:** gtest over the chain model: the same mean as the selected estimate, lower variance. A look at 1TEST's sofa leather and 7TEST's walls while orbiting.

### Full ReSTIR PT: replay smooth bounces, reconnect at the first rough one — Hardest

Path reuse that also covers what reconnection can't: reflections in the club's glossy floor and in ground water, light through glass, the iris behind the cornea.

- **Falcor:** `Modules/ReSTIRPathTracing/`, about 7,600 lines of Slang, the Hybrid shift by default. `HybridShiftTraceRays.slang` `TraceReplayedPath` re-traces the smooth prefix at the destination pixel with the source's seed, then reconnects at the first rough, far vertex, through a compacted work queue (`GenerateRetraceWorkload.cs.slang`). No volume hits (`PathReservoir.slang`).
- **Ours:** no path reuse; path guiding for stills was tried and dropped (1.06× fewer samples on 1TEST, measured 10-29). A replay needs the source pixel's Sobol scramble, index and `seed` (`shaders/gltf_pathtrace.slang` `g_sobolPixel`, `g_sobolIndex`), and the identical code path.
- **Where it pays:** 1TEST's 72% of light after a bounce (measured 10-29), the glossy and refracted paths above, 10TEST's close-ups for the iris. The figure gains least: skin walks and hair don't reconnect.
- **Change:** after the bounce-light slice works, let the reconnection vertex follow a run of smooth events (glass, cornea, a mirror-like floor), and replay that prefix from the stored Sobol state and seed in a compacted pass.
- **Risks:** a replay is a path trace per shift, and a skin walk in the prefix replays dozens of steps. Hair and glass budgets, the DLSS hair cut and the Z-sampling modes must replay identically; the guides must describe the path shown. The 11-05 sparkle and boiling at a larger scale, which stills and the hand-off must not inherit.
- **Difficulty:** Hardest — replayable random numbers through every path feature, a replay pass per shift, new invertibility numerics.
- **Check:** gtests that a replay is deterministic. Before any integration, an offline error-against-time study on 1TEST against a 1024-sample reference (ask first). Then a look at the club's floor and 10TEST's eyes.

### Debug view: how far a reused sample was copied, how long it lived — Easy

A picture of where reuse goes wrong: one look at Casino Strip or the club would show which pixels carry an old or a copied sample, instead of a harness run per guess.

- **Falcor:** `RenderPasses/PathTracer/ResolveReSTIRPTPass.cs.slang` writes copies/288 and age/40 into two channels. The age grows by one while the history's sample is kept and resets when a new one wins (`Modules/ReSTIRPathTracing/TemporalResampling.cs.slang` `writeTemporalOutputs`). Connecting the `dupMap` output turns it on (`RenderPasses/PathTracer/PathTracer.cpp`).
- **Ours:** the 11-05 sparkle was found by eye and by scratch scripts measuring frame-to-frame spread; nothing shows per pixel where records linger or are copied. The Visualization modes (`shaders/common.h.slang` `applyVisualization`) are material views. The record is fully packed (two uint4, W and M as float32), and M, being capped, can't stand in for an age.
- **Where it pays:** only as the first step back into reuse work: it would have shown the palm bark that the walls hid. Tooling, for agents more than for the user's eye.
- **Change:** store M as half precision with an age in the other half (M is at most the cap times 16): 0 when a fresh candidate wins, +1 when the record's sample is kept. A new view in a variant built with both `USE_VISUALIZE` and `USE_LIGHT_RIS` (`VariantKey` already combines them): age/40 in one channel, copies/288 in the other once the duplication pass exists.
- **Risks:** worth nothing while reuse stays compiled out. Half-precision M must keep the chain unbiased.
- **Difficulty:** Easy — a counter in an existing record and one view, in compiled-out code.
- **Check:** extend `LightReuse.ARecordSurvivesItsPacking`; a look in the new view.

### Reciprocal neighbour pairs: half the shifts for spatial reuse — Hard

Halves each pixel's neighbour work, which may decide whether unbiased spatial reuse fits the one-sample moving frame.

- **Falcor:** `Modules/ReSTIRPathTracing/PairedReusePattern/` holds 256×256 tiles (10 spreads, 1 to 5 neighbours) in which pixel p's i-th neighbour has p as its own i-th; `PairedNeighborTransform.slang` offsets and flips them each frame. `SpatialPrecomputeShiftBuffer.cs.slang` does each pixel's K shifts once, and `SpatialResampling.cs.slang` reads the reverse shift from the neighbour. A symmetric `isValidGeometry` makes both ends agree. On by default (`usePairedNeighbors`, about 30 px).
- **Ours:** no spatial reuse, no pass after the trace. `lightReuseSameSurface` (`shaders/light_ris.h.slang`) is one-sided: 2% of this point's depth, normals' dot at least 0.9.
- **Where it pays:** with 3 neighbours, 3 shifts a pixel instead of 6: unbiased, 3 shadow rays and 3 BSDF evaluations instead of 6 and 6; biased, the BSDF half (read from code). The bounce-light slice's shifts save the same.
- **Change:** only after a pass split. Copy the 3-neighbour tiles at spread 16 (BSD-3: keep the notice) into a 256×256×3 buffer, or generate a reciprocal pattern offline. A ray-query compute pass does the K shifts; a second applies the pairwise weights and adds the first hit's light.
- **Risks:** the pass split itself (the trace leaves the first hit's direct light out, a resolve adds it), the largest structural change in this section. Fixed pairs: no choosing a better neighbour, and border pixels lose theirs. The tile repeats every 256 px; look for faint structure.
- **Difficulty:** Hard — a pass split in the every-frame DLSS path, ray queries in compute, a new data asset.
- **Check:** a unit test of the pattern loader: every slot's neighbour points back, under each frame's transform. GPU time per pass, paired against unpaired, on an idle GPU.

---

## Dropped after checking

Proposed, then dropped by the second reader with evidence.

- **Grey colour maps at BC4 size**: Falcor doesn't do this. `TextureAnalyzer`'s channel mask only drives constant-texture removal and a stats log. Falcor never moves a texture to fewer channels or a smaller format, and the constant case is the entry above. What is left is a cooker idea of our own. It would reach new cooks only (docs/scene-memory-plan.md won't recook the cache to BC4), and decoding sRGB after filtering changes the look under minification. If wanted, it goes to the backlog as "count grey sRGB maps first".
- **Anisotropic texture footprints from the ray cone**: the premise is wrong. `texGradScale` defaults to 0 (`shaders/shaderio.h`) and the app never sends `ptTexGradScale`, so `getTexture` reads mip 0 on every hit. Nothing blurs at a slant, and any footprint can only make textures coarser. Falcor's own path tracer doesn't use ray cones: `RenderPasses/PathTracer/PathTracer.cpp` turns RayCones into Mip0. The one live reader of the stretched footprint is the hit signal, which has its own entry above.
- **Stochastic texture filtering**: no payoff here. Every fetch is mip 0 through a linear sampler, so the pixel's samples already filter minified normal and roughness detail after shading: the still's accumulation, and DLSS-RR's history while moving. That is STF's gain. A bilinear tap at mip 0 is one fetch, the same as a point sample, so nothing is saved. Falcor 9.0 defines `StochasticTextureSampler` and uses it nowhere. If the parked neural-compression test returns, the NTC SDK brings its own sampling.
- **Widen the ray cone after a bounce**: tried on 2026-10-29 and not kept (docs/improvements.md, "Every texture is sampled at mip 0"). On 1TEST Camera 3 at 2560×1440, 64 samples, it went from 7.6 to 7.4 s with the same noise, and the image was 0.5% brighter. That frame isn't texture-bound. Falcor's main path tracer doesn't widen cones either: it uses Mip0 or a fixed lod bias after the first hit. Only `RenderPasses/WhittedRayTracer/WhittedRayTracer.rt.slang` does.
- **Strand hair as linear swept spheres**: already turned down in docs/scene-memory-plan.md ("Not doing": not on this GPU). Falcor's version is software (an AABB per segment, the `intersectLinearSweptSphereHan19` intersection shader, a box pass per animated frame), so on the user's RTX 4080 it would replace hardware triangle tests in the hair, which is most of the frame. The hair shimmer it was meant to help has since been resolved (the user, 2026-11-09).
- **Give uncovered pixels a history from the background (dual motion vectors)**: Falcor does it (`Modules/ReSTIRPathTracing/ComputeReuseMotionVector.cs.slang`, after Zeng et al. 2021). But at today's cap of 1, a recovered history at most doubles a narrow strip's candidates, and on 11-05 the facade gained the same at cap 1 as at 4. Spatial reuse fills those pixels from this frame's neighbours, without the occluder motion our records don't keep. Worth a second look only if a long history returns and the strips behind moving figures show as the worst noise.

## Looked at and not taken

Each reader's list of what it read and judged not to fit, condensed.

### Light sampling and emitters

- **Solid-angle sampling of emissive triangles**: Falcor samples them by area too
  (`sampleTriangle`), so there is nothing new; `lighting-audit.md` already rates it low.
- **Equal-area octahedral environment map** (`EnvMapSampler`, mip-chain warping): our alias table
  and the compensated table's CDF inversion keep Sobol stratified, at per-texel resolution for
  photographed suns; equal area would only drop the sin θ our table already carries.
- **Filtered environment lookups by cone** (`computeEnvironmentMapLOD`): blurring what BSDF rays see
  breaks MIS agreement with the alias table, and the environment is importance-sampled already.
- **`EmissiveUniformSampler` and `EmissivePowerSampler`**: we have the power-weighted alias pick
  (`buildAliasTable`) with a light tree above it (`buildLightTree`).
- **Equal odds per light type, and a uniform pick among analytic lights**: we pick per shading point
  by estimate, with a light tree and the environment as one light (`lightPickSet`).
- **Emissive sampling held to one hemisphere** (`lightSampledUpper`, `lightSampledLower`): the light
  pick's cull normal (`cullN`) does the same.
- **SAOH for today's emitter-level tree**: with 65-91 emitters in 1TEST and 7TEST, the 64-node cut
  holds nearly every leaf, so the build heuristic barely matters; folded into splitting large
  emitters.
- **An importance pick of the triangle inside a leaf** (`pickTriangle`): off by default in Falcor
  too, and O(N) a sample; per-triangle flux and finer leaves get the gain.
- **Distance clamp by the node's largest half extent** (`computeImportance`): the same role as our
  `max(d2, r2)` in `light_tree.h.slang`.
- **Per-triangle traversal bitmasks** (`evalBVHTraversalPdf`): parent pointers and
  `emissiveTreeClimb` give the same pdf.
- **Shading with each triangle's average radiance** (RTXDI `useEmissiveTextures=false`): biased, it
  blurs neon letters and signs in glossy reflections; per-triangle flux gets the variance win
  without it.
- **Analytic area lights** (rectangle, disc, sphere): DAZ lights aren't imported
  (`figure_loader.cpp` skips type `light`), and the app's point, spot and directional lights with
  sizes are sampled by cone already.
- **Light profiles on emitters** (`LightProfile`, `BakeIesProfile`, `evaluateLightProfile`): DAZ
  emitters are Lambertian; Iray Uber's Emission Profile is empty on all 39 Casino emitters and in
  every user scene. IES on point lights is already in.
- **IES in the punctual pick estimate**: IES comes only from glTF `EXT_lights_ies`, which no DAZ
  import produces.
- **`PAD_RANDOM_NUMBERS`**: our Sobol path already hands each light sample a fixed four-number `xi`.
- **Fewer light candidates deeper in the path** (32 / vertex²): we have it
  (`ptLightCandidatesDepth`, `lightCandidatesHere`).
- **8-byte alias entries** (an fp16 threshold and two 24-bit indices): a small cache gain on an O(1)
  step; compact emissive records and per-triangle culling shrink the table more.

### Path tracer core and glass

- **SER coherence hints** (`getCoherenceHints`): measured twice with no gain
  (`pathtracer-perf-audit.md`); every ray already reorders, and skipping reorders by ray type
  measured worse.
- **A path-generation pre-pass with V-buffer primary hits** (`GeneratePaths`): we run one megakernel
  with SER, a primary miss ends the path at once, and per-sample jittered camera rays are the pixel
  filter, so there is no primary hit to share.
- **Wächter-Binder ray origins** (`computeRayOrigin`): ours is tighter and scales with the scene:
  PBRT error bounds plus a measured term for the hardware test (`safeOffsetRay`,
  `triangleOffsetDistance`), and Hanika's terminator offset.
- **Shading-normal fixes** (`adjustShadingNormal`, `flipShadingNormal`, the `isValidHemisphere*`
  checks, `FALCOR_BACKFACE_BLACK`): we do more; `bsdfSpecularFrame` clips the specular normal to the
  view, `bumpShadowing` shades bumped diffuse with the relief's own shadow, and `getHitState` flips normals to the ray's
  side.
- **`ShadingFrame::orthonormalizeSafe`**: `getHitState` has the zero- and parallel-tangent
  fallbacks.
- **Falcor's Russian roulette** (by luminance, from the first vertex, off by default): ours follows
  the largest channel with a floor from `RR_MIN_DEPTH`, hair caps, and its own cap inside a walk.
- **MIS heuristic choices** (balance, power two, power exponent): we use the power heuristic; the
  balance form is needed only for reuse, and `lightReuseMis` has it.
- **A BSDF ray from the last vertex for MIS**: we skip that sample and weigh the last light sample
  1, the same result for less.
- **No light samples inside glass** (`kUseLightsInDielectricVolumes`): our shadow rays track media
  and clear crossings are null events, so light inside and behind glass already counts.
- **Ending caustic paths after a diffuse vertex** (`kDisableCaustics`): the same failure as
  approximate caustics, since the iris is lit through the cornea; `ptRegularize` handles the
  fireflies.
- **Delta lobes below `kMinGGXAlpha`, and no light samples on delta lobes** (`applyNEE`):
  point-light catchlights on the tear film (roughness 0.02 or less) and on smooth coats come only
  from light samples; the safe part is the no-shadow-ray-at-clear-glass idea.
- **`kMaxRejectedHits`**: every loop of ours is bounded already: surface, hair, glass and water
  budgets, the walk cap, the camera probe's 32 surfaces.
- **Hashed alpha test** (`calculateHashedAlpha`): tried and dropped on 2026-10-22; our grid-binned
  stochastic opacity is stable under DLSS.
- **Sample generators** (xoshiro, a tiny LCG, Hammersley): our Owen-scrambled Sobol plus PCG is
  better.
- **Per-pixel sample counts with SER or prefix-sum compaction** (`ReorderingScheduler`): stopping
  single pixels measured 2.5%; at the saved cap of 128 with Balanced's minimum of 128 no pixel
  stops, and the user runs Exact, which turns `ptAdaptiveStop` off.
- **Compressed hits and a minimal-payload trace pass** (`HitInfo`, `TriangleHit` as two 16-bit
  barycentrics): nothing stores hits in our one kernel, the payload is 6-7 dwords, and packing the
  shadow payload measured nothing.
- **Thin-lens camera**: `aperture.h.slang` samples bladed apertures, and the physical camera is
  done.
- **Nested-dielectric priorities for the eye and the denoiser guides** (`InteriorList`,
  `handleNestedDielectrics`): the eye is thin films plus chamber refraction (`FV_materials_eye`,
  `chamberIor`) with no media to nest, and ground water is special-cased (`GROUND_WATER_IOR`); glass
  holding liquid is the priority-list idea, and the guides follow whatever the path does.
- **`sqrt(transmission)` per crossing for closed volumes**: an authoring convention; Iray's
  thin-walled refraction tints per crossing as ours does, and the lowering handles the tear film's
  double pass.
- **A reflect-or-refract choice per microfacet** (`SpecularMicrofacetBSDF`): the same as ours; glass
  transmits what its microfacets don't reflect (`bsdfLobeFresnel`, test
  `GlassReflectsAndRefractsByEachMicrofacetsFresnel`).
- **`BeerBTDF` as its own delta lobe, with its path-shortening approximation**: folding the factor
  into the thin-walled transmission tint does the same job, and with the IOR known the exact 1/cos
  θt costs no more.
- **A DAZ solid glass's Refraction Color as Beer absorption**: a solid bottle mesh with no inner
  wall would darken across its whole diameter; keep Iray's per-crossing tint, and Transmitted Color
  only where it is authored.
- **`RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES` on ray queries alone**: the app traces through the RT
  pipeline with SER, so the pipeline flag is what counts; the ray-query flag is an optional extra in
  the `SKIP_AABBS` idea.

### Materials and BSDFs

- **`HairChiang16`**: level; both are pbrt-v3's Chiang, and ours (`hair_bsdf.h.slang`) adds dye,
  melanin, root to tip, card hair from colour, a strand tilted by the normal map, and one offset h a
  hit shared by light sample, BSDF sample and MIS.
- **`LayeredBSDF` and the PBRT `Coated*` materials at runtime**: their evaluation is stochastic and
  their pdf, by Falcor's own comment, a "crude approximation", which breaks MIS and adds noise under
  1-spp DLSS-RR; kept only as the coat's reference in the tests.
- **MERL and RGL measured BRDFs, and their tests**: no DAZ content uses them; a MERL material is
  33 MB, isotropic and untextured, and samples through a fitted proxy. An offline reference at most.
- **`ClothBRDF`** (Charlie, Neubelt, wrapped diffuse): the wrap isn't physical; our v-cavity sheen,
  diffuse transmission and thin scatter cover it, and the real gap is the sheen's weighting (sheen
  that takes only what it reflects).
- **`SheenBSDF` as a layer passing the rest through**: a layer meaning for Falcor's
  `LayeredMaterial`; in our mixture the base already takes the rest. Only its albedo table is worth
  taking.
- **Disney and Frostbite diffuse, Oren-Nayar**: diffuse roughness was declined in
  `material-model-plan.md` (145 mapped surfaces, a look nobody asked for), and Falcor's Oren-Nayar
  is the classic one.
- **Beckmann and the stretch-invariant NDF framework** (`INDF`): GGX covers our content, and
  Beckmann's visible sampling is fragile by Falcor's own comment.
- **Multiple-scattering compensation for dielectrics and rough glass**: Falcor has none either and
  calls it not worth it; we have Turquin's on metals (`ggxMultiScatterFactor`) and albedo layering
  on dielectrics.
- **Thin film**: Falcor has none; we have KHR iridescence (`thin_film_factor`).
- **Diffuse transmission** (`PBRTDiffuseTransmission`, `LambertDiffuseBTDF`): level with
  `KHR_materials_diffuse_transmission` and `thin_scatter.h.slang`.
- **`BSDFIntegrator`**: level with `closure_probe`'s per-lobe albedos and
  `utils/ggx_albedo_table.py`.
- **`getMetallic`** (spec/gloss to metallic): Falcor marks it broken; we read DAZ's spec/gloss base
  mixing directly (`dson/materials.cpp`).
- **Measured conductor and glass spectra** (`Spectra.inl`: silver, gold, copper, BK7 and more): DAZ
  gives metals an F0 colour and dispersion an Abbe number, so little content would drive them; the
  conductor-Fresnel idea covers what there is.
- **Differentiable rendering to fit skin or hair to a photo or to Iray** (`DiffRendering`,
  `WARDiffPathTracer`, `BSDFOptimizer`): Hardest. `[Differentiable]` through `evaluateMaterial` and
  nvshaders' BSDF breaks the C++ build 12 test files rely on; our SER, DLSS and walk path can't be
  differentiated as it is, so it needs a second small tracer; and the skin walk needs differentiable
  volume transport, which is research. There is also nothing to fit to: no Iray reference set, and
  photos come without known lights or geometry. The self-consistent case is the inverse calibration
  tables.
- **Fitting the legacy glossiness-to-roughness mapping by BSDF slices**: `dson/materials.cpp` takes
  roughness as 1 minus glossiness as a stated guess, but a fit needs 3Delight's reference BRDFs,
  which we don't have, and how much of the library uses them is unknown.

### Light and path reuse

- **RTXDI hooks in the path tracer**: ReSTIR DI was built and compiled out (`USE_LIGHT_RIS` 0).
- **RTXDI spatial and spatiotemporal resampling, its bias-correction modes, the disocclusion
  boost**: SDK machinery for a full ReSTIR DI; our temporal reuse with the generalized balance
  heuristic exists (`lightReuseMis`), and spatial reuse is the later step of light tiles.
- **A visibility test on candidates** (RTXDI `testCandidateVisibility`): our temporal reuse stores a
  shadowed sample with W 0, so only lit samples spread.
- **Permutation sampling**: tried on 11-05, +42% frame-to-frame spread on the leather; reverted.
- **Boiling filter**: it lives in the RTXDI SDK, which the clone doesn't include, and Falcor only
  passes a strength of 0; ReSTIR PT has none, the duplication map being its counterpart. It belongs
  to full ReSTIR DI after light tiles.
- **ReGIR world-space light grid**: Falcor passes 0 ReGIR samples, and its RTXDI bridge doesn't
  support it; nothing to read.
- **Previous-frame scene data** (`triangleDataPrev`, `rtAccelPrev`, `USE_PREV_FRAME_SCENE_DATA`): it
  serves temporal reuse with moving emitters or last frame's visibility. Our emitters are static
  props, ReSTIR is compiled out, and the stored shading normal and view (`lightReuseMaterialThere`)
  make the weights exact on a still and close while moving.
- **Area ReSTIR** (film and lens samples in reservoirs, the depth-of-field shift): every sample
  scene has depth of field off at f/22, DLSS-RR antialiases from its jitter, and randomized primary
  hits would no longer match RR's guides.
- **Robust temporal area reuse** (`TemporalRobust*`, floating reservoirs): only for area reservoirs,
  at 8 path re-traces a pixel.
- **Reservoir splatting and stochastic reprojection**: built for motion blur and sub-pixel motion;
  we have no motion blur and reproject the exact surface point (`firstHitPosPrev` through
  `prevMVP`).
- **Compact retrace scheduling** (`RetraceWorkQueue`): needed only with random replay, which is full
  ReSTIR PT.
- **Reservoir compression** (`HitInfoPacked`): our records are packed already (`lightReusePackA`,
  `lightReusePackB`).
- **Specular and delta motion vectors for reuse**: our reuse is the first hit's direct light, which
  moves with the surface; in the indirect slice a smooth first hit keeps its own sample, and RR
  follows reflections through the specular hit distance we give it.
- **Temporal update for dynamic scenes** (`TraceTemporalUpdate`): direct light has it
  (`evaluateReusedLight` takes today's emitter point and pick pdf); for indirect reuse it is a
  listed risk of the reconnection slice.
- **`shouldGetSamePath`**: it guards geometry-ratio Jacobians on a still camera; our direct-light
  reuse has no shift Jacobian, and stills don't reuse.
- **M set by the candidate count whatever the outcome**: our rule since 11-05 (`lightReuseRecordM`).
- **Symmetric neighbour validity** (`useSymmetricCondition`): kept inside reciprocal neighbour
  pairs, the only place it matters.
- **Mixed primary-sample-space and solid-angle parameters, Gaussian-randomized thresholds**: design
  details of the reconnection slice, listed there.
- **The age or duplication map as RR's responsivity mask**: a higher responsivity makes RR trust the
  current frame more, which shows a lingering lucky sample just the same.

### Denoiser guides and post

- **NRD and its inputs** (ReLAX, ReBLUR, `PackRadiance`, `ModulateIllumination`, the demodulation
  and replay outputs of `FetchDenoiserData`): a third denoiser that wants diffuse and specular apart
  at 1 spp. RR covers moving frames and OptiX or OIDN the still, RR takes no emission input and
  demodulates against our albedo guides, and the indirect firefly clamp exists. Its one lesson, that
  the specular hit distance must describe the reused sample, is kept in the reconnection slice.
- **Separate delta reflection and transmission signals**: RR takes one colour; its transparency
  layer is upscale-only, for noise-free overlays, while our glass reflections are path-traced noise.
- **LogLuv and other packed per-pixel formats**: we accumulate in the kernel, so no per-sample
  colour is stored; the guide formats are set in `kRrInnerFormats`.
- **NRD guide details** (roughness under 0.08 as 0, `kNRDMinReflectance`,
  `approxSpecularIntegralGGX`): covered by `dlssEnforceMinAlbedo` and `EnvBRDFApprox2` (the RR
  guide's own formula), with multiple scattering and the coat lobes.
- **Guide properties from the BSDF** (`BSDFProperties`, `getReflectionMotionVectorProbabilities`):
  level; RR's diffuse and specular albedo, roughness and the clear-glass guide are done
  (unreal-ideas pick 4).
- **PSR through mirrors** (`handleDeltaReflectionHit`): RR's route for mirrors is specular motion,
  and a metal already gives zero diffuse and full specular albedo; the specular-motion-vectors idea
  covers it.
- **Diffuse hit distance** (`setNRDSampleHitDist`): NGX marks `pInDiffuseHitDistance` as for
  research only, and the RR guide never mentions it.
- **Sky albedo as Le/(Le+1) to the 1/2.2**, as UE4 does: RR asks for 0.5 on sky pixels, which we
  write; OptiX and OIDN get the normalised background colour.
- **Falcor's `DLSSPass`** (exposure texture, sharpness): super resolution only. RR supports neither
  exposure nor sharpening (guide 3.7), our SR create sets AutoExposure, and Falcor never shows reuse
  under RR.
- **Jitter patterns** (Halton 32, Stratified 16, the camera's jitter generators): DLSS frames run an
  unbounded Halton(2,3) index (`dlssJitter`), past RR's 32-position minimum, and stills use Gaussian
  subpixel jitter on Sobol.
- **Motion vectors from previous vertex data**: per-prim previous positions and per-instance
  previous transforms already feed the DLSS motion tables (`prevVertexPositions`,
  `prevRenderNodeObjectToWorld`).
- **SVGF and TAA**: DLSS-RR does the temporal reconstruction; a second hand-made filter would be a
  step back.
- **Kahan or double accumulation** (`accumulateSingleCompensated`, `accumulateDouble`): our RGBA32F
  running mean drifts about 7e-6 relative at 4,096 spp and 1e-4 at a million, far under one 8-bit
  step.
- **EMA accumulation**: stills stop at Max Samples and moving views are DLSS frames; nothing needs a
  moving average.
- **`CrossFade`** (by frame counts): `DenoiserHandoff` blends from DLSS to the denoiser by a
  smoothstep over samples per pixel (`handoffWeight`).
- **OptiX `hdrIntensity` and `hdrAverageColor`**: left null, OptiX computes them per image, the same
  when the image isn't tiled.
- **OptiX `denoiseAlpha`**: nothing exports a transparent background; alpha is copied.
- **Tone-mapping operators** (Reinhard, Hable, a Narkowicz ACES fit): ours (`ToneMapMethod`: Filmic,
  Uncharted2, ACES, AgX, Khronos Neutral) covers them; Reinhard adds nothing over Neutral or AgX.
- **Auto exposure by log-average luminance**: ours is a histogram with a median and centre metering
  (`autoExposure`, `enableCenterMetering`), and the app sends `tmAutoExposure` 0 with its own
  physical exposure.
- **White balance by CAT02 from Kelvin**: `getColorCorrectionMatrix` does Kelvin plus a Duv tint in
  CMCCAT2000, folded into one matrix with the exposure.
- **Physical exposure from f-number, shutter and ISO**: in `cameraExposure` (`src/lib/camera.ts`),
  calibrated to `CD_PER_UNIT`.
- **Spectral helpers** (CIE tables, D65, named illuminants, blackbody): the renderer is RGB; white
  balance already works on the Planckian locus with Duv, and emission temperature uses MDL's
  CIE-fitted blackbody (`temperatureTint`). The app's swatches use Tanner Helland's fit
  (`kelvinToHex`), but only as picker colours.
- **Camera sensor curves** (Canon, Nikon, Sony, Hasselblad): meaningless without spectral rendering;
  our physical camera is exposure only.
- **`SimplePostFX`** (vignette, chromatic aberration, barrel distortion, saturation curve, ASC-CDL):
  unreal-ideas already dropped grading and vignette, which no UI sends; aberration and distortion
  are lens defects the physical-accuracy target doesn't ask for. *Asked for on 2026-11-10 and built as
  part of the Footage looks (improvements.md, Done), off unless a look turns them on.*
- **`GaussianBlur` and `Composite`**: building blocks; the bloom idea covers the one blur we'd want.

### Haze, volumes, displacement and strands

- **`HomogeneousVolumeSampler` for the skin walk**: ours is a superset, with spectral MIS by
  throughput, free flights drawn before the trace, and walk guiding (`sampleFreeFlight`,
  `walk_guide.h.slang`); Falcor's variant saves few steps at skin albedos near 1.
- **Russian roulette in ratio tracking, on shadow rays through skin**: done; `shadowCrossSurface`
  roulettes below `SHADOW_ROULETTE_BELOW`, and homogeneous transmittance is analytic
  (`shadowMediumTransmittance`).
- **The path tracer's homogeneous volumes** (absorption only): less than ours, which scatters, walks
  and samples lights in the medium.
- **Dual Henyey-Greenstein phase**: DAZ authors one SSS Direction, so nothing would drive a second
  lobe.
- **Null and isotropic phase functions** (`IPhaseFunction`): we have HG with the same isotropic
  guard (`sampleHenyeyGreenstein`).
- **Emissive grid volumes and grid sequences** (direct and blackbody): no fire, explosion or
  animated volume in the DAZ content the app loads.
- **NanoVDB HDDA traversal and PNanoVDB in shaders**: Falcor's own bricked path supersedes it, and
  converting offline keeps the dependency out of the renderer (the bricked-majorants idea).
- **SDF grids and CSG as geometry** (`NDSDFGrid`, SVS, SBS, SVO): DAZ content is meshes, with no SDF
  assets or editing.
- **SDF hits as collision** (`SDFVoxelHitUtils`): collision belongs to the physics library
  (`distance_field.hpp`), outside this review.
- **A height-field march for ground water** (`traceHeightMapEstimated`): the waves are gentle and
  drawn as normals, so there are no silhouettes to gain.
- **Ribbon joints placed on a spline at today's point count** (`CubicSpline`): measured on Elegant
  Wave, putting the inner point on the curve moves it about 0.08 mm at the median and 0.3 mm at p99,
  and vertex tangents already interpolate; it matters only with point decimation.
- **Poly-tube hair, and swept spheres on this card**: tubes cost 8 triangles a piece against the
  ribbon's 2, on the largest memory item and most of the frame; linear swept spheres need hardware
  the RTX 4080 lacks (the RTX 50 case is its own idea).
- **Tube-hit ray offsets and both-sided light samples** (2.1 times the radius): ribbons are sheets,
  lit from both sides (`bothSides`) and offset by `safeOffsetRay`, so the tube self-shadowing it
  fixes doesn't arise.
- **Reshetov's bilinear-patch intersector for ribbon quads**: one procedural primitive in place of
  two hardware triangles is slower on Ada.
- **`keepOneEveryXStrands` with `widthScale`**: we have it as `thinLines` with width compensation
  (`Ribbon::widths`).
- **Sorting card-hair triangles by alpha with min/max samplers**: opacity micromaps, finer than a
  triangle, measured 8-14% at best and were rejected.
- **Differentiable rendering to calibrate strand stiffness**: stiffness is a simulation parameter,
  so the loss belongs in geometry; a derivative-free fit over fv_parity's drape step, about 50
  solves at 0.55 s, takes under a minute. Rendering adds nothing, and physics is outside this
  review.

### Scene, memory and load

- **One world-space BLAS for static meshes** (`pretransformStaticMeshes`, `createMeshGroups`):
  probed on 2026-10-29, 1TEST went from 514 to 362 BLASes with no change in the still, and merging
  across props needs `GeometryIndex` in the shaders. Sharing identical props pays instead.
- **Splitting large mesh groups** (`splitMeshGroupMidpointMeshes`): Falcor splits only static
  groups, our one oversized BVH is a dynamic strand hair, and static props are within limits.
- **TLAS refit instead of rebuild**: our backend has `TlasMode::eUpdate`; a rebuild over a few
  thousand rows is a fraction of a millisecond, and refits degrade as figures move.
- **`SceneCache`**: measured and rejected, since reading a geometry cook takes as long as building
  (`scene-memory-plan.md`); Falcor doesn't cache BLASes either, and Vulkan's serialized BLASes are
  tied to the driver.
- **`Skinning.slang`**: ours (`skinning.comp.slang`) does more: 8 influences, linear and
  dual-quaternion blend by DAZ's share, normals by cofactors.
- **Keyframed vertex and curve caches** (`AnimatedVertexCache`, `UpdateCurveVertices`,
  `UpdateCurvePolyTubeVertices`): DAZ clips play through skinning, ribbon offsets turn with the
  posed frame in `stencil.comp.slang` with a BLAS refit (a rebuild measured the same), and cloth and
  hair come from our own physics library.
- **Ray cones with curvature, ray differentials and refraction cones** (`TexLODHelpers`,
  `coneTexLODValue`): tried on 2026-10-29 and not kept, with the same time and noise and the image
  0.5% brighter (`improvements.md`); only the camera hit on moving frames is taken, and a refraction
  cone would only refine the iris behind the cornea.
- **16-bit indices for small meshes**: figure meshes pass 65K vertices, and on props it saves a few
  MB.
- **f16 texture coordinates** (`quantizeTexCoords`): Falcor itself keeps f32 except on
  emissive-textured meshes, and f16 on DAZ UV tiles is texels wide at 4K.
- **Vertex welding** (`mergeDuplicateVertices`): DAZ meshes are welded when built (`figure/mesh`).
- **`removeDuplicateMaterials`**: material rows are small; matching only matters as the gate for
  sharing identical props.
- **Turning all-opaque cutouts opaque** (`optimizeTexture`): measured; none of the 65 cutout maps
  across the four test environments is all opaque or all clear.
- **`TextureManager` and `AsyncTextureLoader`**: we have the decode pool (`ImageDecodePool`),
  prefetch, stand-ins, 512 MB decode batches and GPU-made mips; raising textures off the frame was
  measured and dropped.
- **UDIM textures**: DAZ figures map UV tiles to separate surfaces with their own materials.
- **GPU BC4 encoder** (`BC4Encode.slang`): our cooker already encodes BC4, BC5 and BC7 with
  intel_tex (`texcache.rs`).

### Debugging and testing

- **Falcor's profiler** (`Profiler`, `TimeReport`, `FrameRate`): we have nvapp's `ElementProfiler`,
  vk_gltf_measure's windowed medians (`mcp_timing.cpp`), the harness and the `[fv-time]` logs.
- **Aftermath integration and crash reporting**: `gpu_crash_trail` (checkpoints,
  `VK_EXT_device_fault`, buffer and image journals, the binding report) and `USE_NSIGHT_AFTERMATH`
  go further.
- **NVAPI ray-tracing validation and its per-frame flush** (`flushRaytracingValidation`): D3D12
  only, its Vulkan branch a TODO; on Vulkan the driver hands messages to a debug messenger and
  nothing needs flushing. The Vulkan wiring is the RT-validation idea.
- **WarpProfiler's `GPU_TEST`**: we have no GPU test fixture; a Slang compile test and a host decode
  test cover what can be tested without one.
- **`warpDivergence` by `WaveMatch`**: it lowers to `subgroupPartitionNV`, an extension we don't
  enable; a `WaveReadLaneFirst` and ballot loop counts the same.
- **GPU BSDF tests** (`BSDFTests` chi², `MicrofacetTests`, `BSDFIntegratorTests`): CPU-compiled
  equivalents exist (`SamplesFollowTheReportedPdf`, furnace, reciprocity and albedo-fit tests in
  `test_bsdf_lobes.cpp`); a GPU run is part of the GPU test fixture idea.
- **The pbrt hair reference** (`HairChiang16_PbrtReference`): our fibre BSDF is averaged across the
  fibre for ribbons, so a per-h reference differs by design; energy and sampling are tested
  (`test_hair_bsdf.cpp`).
- **Sampling tests** (alias table, low discrepancy, generators): `test_alias_table.cpp` and
  `test_sobol.cpp` cover ours.
- **`MinimalPathTracer` as a reference integrator**: render tests and the `pt*` switches already
  give reference setups.
- **Stored reference images per test** (`test_PathTracerReload`): B opened after A against B opened
  fresh, in one build, needs no stored images and can't go stale.
- **`ImageCompare`**: four simple metrics and a heat map, a few lines of numpy; its "MAE" squares
  the difference. Its relMSE goes into the error-vs-reference script.
- **`ErrorMeasurePass` live in the app**: an error against a loaded reference does nothing for the
  user; the script gives the same numbers headless.
- **Pixel-stats extras** (a volume-lookup counter, a per-pixel time output from the G-buffer):
  folded into the path-stats and shader-clock heat maps.
- **The diffuse albedo multiplier** (`SCENE_DIFFUSE_ALBEDO_MULTIPLIER`): we have a clay view
  (`Visualization::eClay`).
- **`InvalidPixelDetectionTests`, `DebugConsole`, Falcor's Python test runner and the JERI viewer**:
  a pass test, a Windows console helper and test plumbing; `baseline-report.html` and the
  golden-image gate cover viewing.
- **`TestPasses`** (`TestRtProgram`, `TestPyTorchPass`): plumbing tests for Falcor's program binding
  and PyTorch interop; nothing of ours matches.

### Framework and API

- **Material-system dynamic dispatch** (128-byte blobs, a type registry): we gate features at
  compile time on our own `fv::mat::Material` rows; dispatch adds nothing at our scale.
- **The device's shader cache** (`maxShaderCacheEntryCount`): we have the pipeline cache, the
  embedded variants and our own driver cache folder (`__GL_SHADER_DISK_CACHE_PATH` in `main.cpp`).
- **Deferred releases and per-frame transient heaps**: we have them as the resource free ring
  (`resource_free_ring.hpp`).
- **GPU sort, scan and reduction utilities** (`BitonicSort`, `PrefixSum`, `ParallelReduction`,
  `ColorMapPass`): the alias table and light tree build on the CPU in about 0.1 ms, and wave sums
  with atomics are enough for the false-colour and path-stats views.
- **Raster-only scene flags** (`unifyTriangleWinding`, `Scene::rasterize`): there is no rasterizer,
  and the path tracer doesn't cull back faces.
- **Importing pbrt-v4 or Mitsuba scenes**: it needs parsers plus a lowering into glTF materials;
  exporting a few of our own test scenes is cheaper and tests the code we ship.
- **The PBRT importer's `LoopSubdivide`**: DAZ content goes through our own SubD.
- **Its `EnvMapConverter`** (equal-area octahedral to lat-long): the user's domes are lat-long HDRs
  already.
- **Its `TextureAlphaMerge`**: the texture cooker (`texcache.rs`) already composes alpha.
- **PBRT and Mitsuba hair lowering** (sigma_a, melanin to colour): our hair is already
  melanin-based.
- **2D SDF drawing** (`SDF2DDraw`): overlays come from the webview and our gizmo shaders, with no
  complaint about them.

## Gaps

- **Nothing was built or run:** every call here is from reading Falcor 9.0's source; no Falcor pass
  was rendered beside ours.
- **Path tracer, not read:** `TracePassMinimalPayload`, and `IntersectionHelpers` beyond the
  swept-sphere test. Only skimmed: `MinimalPathTracer`, the sample generators' bodies and the
  texture-LOD helpers.
- **Lights:** `LightProfile.cpp` skimmed, the analytic lights in `LightHelpers` judged from the
  function list. The RTXDI SDK isn't in the clone, so its boiling filter, ReGIR and bias-correction
  code went unread.
- **Reuse:** the ReSTIR PT module's `PathTracer.slang` and `ReSTIRPathTracing.cpp` read in part; the
  paired-reuse pattern tiles not opened; the light-tile alias tables and `DLSSPass` skimmed.
- **Materials, not read:** `BSDFIntegrator`, `MaterialSystem`, `StandardMaterial.cpp`, RGL,
  `ClothMaterial`, `MERLMix`, the Lambert and simple BTDFs, the Disney and Frostbite diffuse bodies,
  `LobeType`, `BSDFConfig`, and the PBRT dielectric, diffuse and diffuse-transmission instances. So
  "level" for `BSDFIntegrator` and diffuse transmission, and the call on dynamic dispatch, rest on
  names and tests, not code. Read in part: the NDFs, Oren-Nayar, coated diffuse, `InteriorList`.
- **Volumes and SDFs:** the SDF code skimmed, the rest of `Scene/SDFs` and `Utils/SDF` listed only
  (2D SDF drawing was dropped from the listing); `BC4Encode.h` and `GridVolume.h` by head and grep.
- **Scene:** `TextureManager` and `TextureAnalyzer` from their headers, `AsyncTextureLoader` not
  opened; `SceneCache` only for what it stores; `processMesh` only its merge and 16-bit parts.
- **Denoiser and post:** `GaussianBlur` and `Composite` listed only; TAA and SVGF skimmed;
  `NRDPass.cpp`, `AccumulatePass.cpp`, `CrossFade` and `ColorUtils.h` by grep.
- **Testing:** of Falcor's test suite only the file list, the hair tests, `StructuredBufferMatrix`
  and the chi² part of `BSDFTests` were read; the sampling, microfacet, integrator and invalid-pixel
  tests were judged by name. `TestPasses`, `ColorMapPass` and the JERI viewer were listed only;
  `DiffRendering` read as a file list plus two files, `WARDiffPathTracer` skimmed.
- **Importers:** PBRT and Mitsuba read in part (READMEs, materials, the area light, media).
- **Our side:** `improvements.md` grepped, not read through; `pathtrace_functions.h.slang` and
  `pbr_material_eval.h.slang` read in parts; `thin_scatter.h.slang` (which the diffuse-transmission
  call leans on), `flake_noise.h.slang`, `woven_opacity.h.slang` and the GGX albedo table not read
  in detail.
