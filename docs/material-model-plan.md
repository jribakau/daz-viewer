# Own material model: plan (2026-10-28, redirected 2026-10-30)

**Status 2026-10-30: M0 and M1 done** (M0: renderer 9023f58 to 68e5c93; by-eye checks passed). What M0
reads but can't carry in today's lowering is listed in [improvements.md](improvements.md), under "DAZ
inputs M0 reads but does not use yet".

**Status at the end of 2026-10-30: the plan since M2 is done; the owner's by-eye check of step 4 passed.**

**The plan changed on 2026-10-30.** M2 brought Adobe's OpenPBR closure into the path tracer and it cost 10x
the trace at 4K against a budget of +10% ("What M2 measured"). The owner chose to drop it and own the
pipeline: **see "The plan since M2" just below, which replaces M2 to M6.** Everything further down is the
original plan and what it found, kept for its findings about DAZ and the code; where it says OpenPBR is
the closure or the stored material, it no longer holds. Decisions M1–M14 were signed off for that plan;
M4 (renderer-owned shaders), M6 (physical layering), M7 (a second lobe, not a coat), M8 (coat colour) and
M10 (full coat darkening) carry over, M3 and M5 are void.

## The plan since M2

```
DAZ or glTF -> our own small material -> shader row -> our closure       (glTF only when writing a file)
```

We already own the closure (nvshaders in our nvpro_core2 fork) and the path tracer. What we don't own is
glTF in the middle. The material holds only what we render: base, two specular lobes, a coloured coat,
sheen, transmission, scattering, emission and hair. A field earns its place by visibly changing something.
OpenPBR stays a reference for formulas, with no tie to its spec. Each step lands alone, and the work can
stop after any of them with a working app.

| Step | What | Check |
| --- | --- | --- |
| **1. Remove Adobe's closure** | The vendored code, its switch and its table buffer. Tests that aren't about it stay. **Done 2026-10-30.** | The closure baseline's entries unchanged |
| **2. Physics in our closure** | Coat darkening, emission under a coat, energy compensation. **Done 2026-10-30; the owner's by-eye check passed.** Coat colour goes to step 4, as it needs a row field and a lowering. EON is left out: 145 mapped surfaces in the library, and a look nobody has asked for | Unit tests; 4K A/B: +3.2% (36.2 to 37.4 ms/sample, budget +10%); the owner by eye |
| **3. Our own material, no visual change** | DAZ and glTF convert into it, and it feeds today's row unchanged. Edits, the Material panel, scene files and export move onto it. **Done 2026-10-30** | Every row of the library byte for byte, in all four skin modes: 0 of 19,833 surfaces moved |
| **4. What glTF can't carry** | A real second specular lobe and a coloured top coat, **both done 2026-10-30; the owner's by-eye check passed, with the coat's colour tinting its reflection (M8 reversed)**. One skin description in place of the four lowerings: **not built**, see below | Unit tests; the sweep; the owner by eye |

**What step 3 changed:** nothing on screen, by construction, and the path a material takes.

```
DAZ Surface -> lower() ------------> fv::mat::Material -> MaterialRecord -> GltfShadeMaterial
glTF file ---> mat::fromGltf() ----^                   \-> mat::toGltf() -> a file
```

- **`fv::mat::Material`** (`figure/materials/material.hpp`) is what the retained scene keeps. A lobe is optional,
  because which are present decides the shader's features. `lower()` fills it directly; glTF JSON is gone from
  the lowering.
- **One packer.** `MaterialCache` packs the row from the material, and the frozen editor's glTF materials convert
  first, so the two scenes can't disagree. Feature detection, TLAS bits, sRGB slots and tangents read it too.
- **A model's edits** apply to it, and the Material panel reads it. A model's export with no edits on a material
  still writes the file's own bytes. Scene files and the `material.set` keys don't change.
- **What a file carried that nothing reads** (other extensions, extras, on a material or a map) is kept and written
  back. A `pbrMetallicRoughness` object's own extras and extensions and `MSFT_lod` are not, on a model that has them
  (not looked for: the lowering writes neither, so only an imported glTF file could).
- **Checked by:** the sweep hashes each surface's row, texture infos, TLAS bits, features, sRGB slots and tangents,
  with a texture's number and flips drawn from its request. Baselines from the code before the change, one per skin
  mode, then the code after: 0 of 19,833 moved in each. Two runs on the old code agreed first. Each material
  also reads back from `toGltf` identical, over the library (measured and thin modes). The 150 lowering tests read the
  same JSON keys through `materialJson`. A unit test fills every field and checks its row field by field.
- **Only tests with fixtures reach the rest:** the library has no iridescence, dispersion, retroreflection or
  specular-glossiness, which `EveryFieldOfAMaterialReachesItsRow` covers.

**What step 4 changes,** each landing alone:

- **The second specular lobe. Done 2026-10-30.** DAZ's tight dual lobe is `Material::specular2`, its own lobe in the
  closure, under the coat and over the rest. It used to share the coat's slot, and a surface with both folded the
  lobe into the base specular, losing its sharp highlight and its roughness.
  - 265 of 19,833 surfaces have both (108 Iray, 157 PBRSkin). Those are the only ones that move: 101 by more than
    0.005 in total albedo, up to 0.057. The 617 with only the lobe stay within 0.002, the sweep's noise, with
    the lobe's weights unchanged under its new name.
  - 4K, against step 3: 35.3 to 35.7 ms/sample, +1.3%. The row didn't grow in floats: the coat's flag and pad became its weight and
    roughness. No new shader variant: it shares the coat's feature gate.
  - The real-time view (its BSDF has no such lobe) and files for other tools keep today's fold. The Material panel's
    clearcoat sliders move the coat where a surface has one, else this lobe, as they did.
- **The coat's colour. Built 2026-10-30, and not as decision M8 said.** M8 had the colour absorb what lies under
  the coat, OpenPBR's way. DAZ's own definition is otherwise, and the library's content rules it out:
  - `irayubermaterial.mdl` tints the coat's **reflection** in all three modes of Top Coat Color Effect, and takes
    the colour's share out of the weight in the two Scatter & Transmit modes. Nothing absorbs under it. `pbr_skin.mdl` tints the same way.
  - Authors use it that way. In the clothing, hair and character files, of 408 mapped colours on surfaces with a coat, 167 are a cloth **height** map and 52
    the surface's own base colour. Absorbing would multiply the cloth by its height map, and square the armor's base colour.
  - So `Clearcoat::color` and `colorMap` tint the lobe, and what lies under the coat keeps the share an untinted coat
    leaves it. PBRSkin's colour no longer dims the coat's weight. Uber's colour and map are read for the first time. The real-time
    view and files keep the old dimming, and don't ask for the map. Reversing this later means tinting the lobes under the coat in `evaluateMaterial` and no longer tinting the coat's own.
  - The sweep: 1,200 Iray surfaces in the library have a coloured coat, mapped or flat. 904 surfaces move over 0.005 in
    total albedo, all with a coat, up to 0.13 (flat near-black coats on office props). The sweep's textures are neutral, so a mapped colour's effect doesn't show in it: that's the by-eye check.
  - Still unread: Top Coat IOR, Layering Mode, Reflectivity and the curve's parameters. The coat's index stays 1.5.
- **Both, on the trace:** 4K, DEX Polina 9 in the Boho Shorts Outfit, warm cache: 33.8 to 34.8 ms/sample, +3.0%, against step 3.
  With step 2's +3.2%, about +6% against the budget of +10%.
- **One skin description: not built.** The skin mode is a dropdown in the Render tab (thin, Iray volume, measured)
  that works by lowering again. A single description behind it would change nothing on screen and risk every skin, and
  this plan's rule is that a field earns its place by visibly changing something. Pick it up if something needs to switch
  skin modes without a lowering (a per-figure mode, or a preview that keeps its look).

**What the by-eye check looked at** (RTX, under `People/`):

- Second lobe: `Genesis 9/Characters/Mitsuki.duf` and `.../CHT Ava for Genesis 9.duf`. Skin keeps its tight highlight under the coat.
- Coat colour by the base map: `Genesis 8 Female/Clothing/Throne Defender Armor/Throne Defender !All.duf`,
  `.../Boho Shorts Outfit/Boho Shorts Outfit - 00 Outfit.duf`, `.../Lingerie Robe Set/Lingerie Robe !Outfit.duf`.
- Coat colour by its own map: `Genesis 9/Hair/FeSoul/FE Natural Short Hair/FE Natural Short Hair.duf`.
- Coat colour by a height map, the odd one: `Genesis 9/Clothing/Out Of Touch/OOT Front Ruffled Top And Skirt`.

**What step 2 changed:**

- **Energy.** The lobes weigh microfacets by the exact Fresnel, but the layers below were charged by Schlick's
  albedo, up to 0.02 short at index 1.5. A white base gave back 2.0% too much, 3.7% under a coat. Now 0.5% and
  0.7% (`ggxDielectricAlbedo`, no new table). Over the fixtures, totals move by at most 1.4%, at grazing views.
- **Coat darkening** is OpenPBR 1.1's (1 - K) / (1 - E K), at full strength (decision M10). A base of 0.3 under a
  full coat keeps about 0.53 of its colour, and dark colours deepen. White and clear glass don't change, nor does
  DAZ's second specular lobe, which shares the coat's slot (`fvDualLobe`), so skin doesn't. **This is what shows:**
  surfaces with a real top coat get darker, about 25% on a mid colour at DAZ's common weight of 0.5, which Iray doesn't do. If
  it reads as wrong by eye, the strength is one number. Checked on 2026-11-09 against the coat and the base
  stacked exactly ([falcor-ideas.md](falcor-ideas.md)): over a diffuse base it is physics, a little short of it
  (0.53 of a 0.3 base against 0.49). The open gap is a base with its own reflection, which under a coat sees the
  bent view ([improvements.md](improvements.md)).
- **Emission** under a coat loses what the coat reflects and gives back to the base, in the BSDF hit and the light
  sample alike. The light sample reads the row's factors, not the base's textures.

Items to look at, with real top coats: `Genesis 8 Female/Clothing/Boho Shorts Outfit`, `.../Lingerie Robe Set`,
`.../Throne Defender Armor`.

Item 8 of [foundations-roadmap.md](foundations-roadmap.md). Builds on the retained scene
([retained-scene-plan.md](retained-scene-plan.md)), whose material record keeps a glTF material
until this item ("Item 8 replaces the payload behind the same record"). Decisions are marked
**M1–M14**, not to be confused with the phases M0–M6.

## The plan in one page

Today every material is a glTF material. DAZ surfaces are lowered to glTF metallic-roughness plus
KHR and FV extensions (`figure/materials/lower.cpp`). The retained scene stores that glTF material.
The shader unpacks it into `GltfShadeMaterial` and then into nvshaders' `PbrMaterial`, a weighted
mixture of seven lobes. Three things follow from this:

- **What DAZ authors doesn't fit.**
  - Iray stacks up to three specular lobes, a coloured top coat, translucency and a scattering
    volume. glTF has one specular lobe and one clearcoat, so the lowering folds and drops: the top
    coat and the tight dual lobe compete for the only coat.
  - Skin is four different lowerings, one per skin mode, not one description.
- **The parser reads several DAZ channels wrongly**, found by reading DAZ's own MDL. These are
  bugs in today's code, whatever the model:
  - PBRSkin's scattering law;
  - Metallicity Enable and Top Coat Enable;
  - the weight maps that are dropped.
- **The shading is not a layered material.** Lobe weights depend only on the view direction. A coat
  neither darkens nor tints what is under it. The path tracer and the rasterizer disagree on the
  clearcoat's Fresnel, emission under a coat and sheen.

The plan makes OpenPBR 1.1 the material every format lowers into: DAZ surfaces, glTF and the
importers' formats. A few extensions cover what OpenPBR lacks: a second specular lobe, hair
fibres, the detail layer. It goes in order:

1. Fix the DSON reading first, in today's lowering, because it pays on its own.
2. Build the oracles a migration needs.
3. Bring the OpenPBR closure into the path tracer behind a switch, fed from today's data, so it can
   be compared by eye before anything else moves.
4. Replace the stored material.
5. Edits and export follow, and the rasterizer last.

**DAZ's Iray shaders compiled by the MDL SDK are left out (M1).** The roadmap row asked for them,
and the investigation found that route closed:

- The mapping from Iray Uber's channels to its MDL is compiled inside DAZ Studio's plugin, not on
  disk.
- DAZ's MDL files may not be copied.
- The SDK has no SPIR-V or Slang back end.
- Running Iray's shaders would aim at Iray parity, which the owner set aside on 2026-10-26 in
  favour of physical accuracy.

| Phase | What | Size *(est.)* |
| --- | --- | --- |
| **M0** | Read DAZ faithfully: the channel-semantics bugs, in today's lowering | M |
| **M1** | Oracles: the glTF-to-closure step on the CPU, a library sweep, a linear still capture | M |
| **M2** | The OpenPBR closure in the path tracer, behind a switch, fed from today's row | L |
| **M3** | The material record: OpenPBR plus extensions replaces the glTF payload; DAZ and glTF lower into it | XL |
| **M4** | Edits, the Material panel and scene files on the new model; DAZ parameters made editable | L |
| **M5** | Export: OpenPBR to glTF, and our own files keep the full model | M |
| **M6** | The rasterizer from the same record | M |
| Later | MDL as a reference (M1); bump in the shader (M12); refracting corneas (M13); OpenPBR 1.2 (M2) | — |

## What the code does today

**From DSON to a surface** (`figure/dson/materials.cpp`)
- A material's channels are merged layer by layer: the geometry's library entry, the shader's
  definition (for example `PBRSkin.dsf#PBRSkin`), then the scene material. `figure_loader.cpp`
  loops over the layers, and `collectChannels` merges each one.
- `Material::channels` keeps the raw values, so `Surface` is always derived. `parseSurface`
  re-parses it after every preset, override or restore.
- The shader is detected by which channels exist: PBRSkin, Iray Uber, or legacy. The shader's
  identity (`uber_iray`, `daz_brick`, the MDL module) is not kept.
- Semantics also hang on surface names:
  - `classify` gives the kind;
  - `skinRole` (`lobes.cpp`) gives skin roles;
  - `eyeShell` (`lower.cpp`) finds the tear film;
  - `parseSurface` drops refraction on hair and lashes.

**From a surface to glTF** (`figure/materials/lower.cpp`, `lobes.cpp`)
- `lower(Surface, Edits, LowerOptions)` writes glTF metallic-roughness plus KHR extensions and the
  FV ones: `FV_materials_subsurface`, `_detail`, `_hair` and `FV_texture_flip_green`.
- `specularLobes` folds Iray's glossy layer and the broad dual lobe into `KHR_materials_specular`.
  The tight lobe becomes the clearcoat unless a top coat holds it.
- Some colours are baked into the base colour image by the cooker, Rust's `texcache.rs`, whose
  C++ twin for GLB export is `composeImage`:
  - makeup and hair translucency;
  - iris and sclera colours;
  - recolour and tone;
  - layered images.

  Without a map, these become factors instead.
- Bump is baked into the normal map with a height constant (`kBumpHeight`, 0.25 mm, set by eye).
- Displacement Strength's map is baked the same way, at its own range (Maximum less Minimum
  Displacement times the strength, 2 mm by default), summed with the bump's height when the surface has
  one; left out under a normal map, which most often carries the same relief.
- Skin is a `SkinMode` lowering option (raster, thin, volume, measured). The app's default is
  measured, which ignores the file's medium and uses Jensen's skin distances.
- Lowering takes facts about the geometry: emission strength (from the emitter's area), strand
  directions, iris discs, metres per UV, whether a tear film is present.

**The record and the GPU row**
- `MaterialRecord::payload` is a `tinygltf::Material` (`src/scene_retained.hpp`).
- Residency derives everything from the glTF payload (extension names, factors, alpha mode and
  extras):
  - shader feature bits (`detectMaterialFeatures`);
  - colour spaces (`srgbTextures`);
  - TLAS flags and walk-through, the latter from `extras.fvWalkThrough` (`materialBits`);
  - tangents (`materialNeedsTangents`).
- `MaterialCache::convertOne` packs `GltfShadeMaterial`: a base block, 17 extension blocks and 27
  `uint16` texture slots, about 408 B.
  - Static_asserts pin its alignment, its size's multiple of 8 and the base block's offsets.
  - Widening the slots was deferred (D17).
- About fifteen shader sites read raw `GltfShadeMaterial` fields rather than the closure:
  - `getShadowTransmission` and `shadowSurfaceBoundsMedium`;
  - `makeHairHit`, `getOpacity` and the `unlit` check;
  - emitter selection and sampling (the emissive texture);
  - the DLSS guides (`dlssClearGlassFromFactors`, `dlssIsThinWalled`, `nrMask`);
  - the diffuse exit's IOR, the thin-preview tests on the scatter strength, and the sclera's
    shadow spread;
  - the raster's rays.
- The rasterizer calls the same `evaluateMaterial` (`gltf_raster.slang`).

**The BSDF** (nvshaders `bsdf_functions.h.slang`, tracked upstream; 688 changed lines are ours)
- `computeLobeWeights` picks among coat, sheen, metal, dielectric specular, transmission, diffuse
  transmission and diffuse, by the view direction alone.
- Energy compensation: Turquin's applies to the metal only. The dielectric specular and the coat
  are albedo-scaled, and transmission keeps uncorrelated Smith.
- The diffuse is Lambert, with no diffuse roughness. The metal is Schlick, with OpenPBR's F82 edge tint
  where a surface names a metal (`FV_materials_edge_tint`, 2026-11-07); no file authors one.
- Hair swaps in a Chiang fibre BSDF (`shaders/hair_bsdf.h.slang`).
- Subsurface is a random walk inside a closed mesh. The diffuse exit, diffuse entry and thin
  preview are integrator flags.
- The rasterizer has a different BSDF, the Khronos sample viewer's (`pbr_direct_eval.h.slang`).

**Edits and files**
- `material.set` keys are in `figure/materials/edits_json.cpp`.
  - The numeric keys are glTF quantities: roughness, specular, metalness, clearcoat, emissive.
    On a figure, most of them override the lowering's output factor, after its own rules such as
    the eye clamps. Colour, makeup, tone, recolour and the maps act on the lowering's inputs.
  - On a model, an edit overrides the glTF factor (`src/fv_model_material.cpp`).
  - Some DAZ parameters have no key of their own:
    - lobe 2 and the ratio;
    - translucency, the SSS colour, and refraction;
    - the coat's colour and IOR;
    - the fibre's β.
  - The SSS distance has only a scale (`scatterScale`, measured mode). On ribbon hair, roughness,
    specular and recolour reach the fibre indirectly.
- Scene files (`SCENE_VERSION` 2) store the edits by surface name, in that vocabulary.
- A figure's GLB export forces raster skin and drops fabric. It also loses iris, tone and tint
  edits, because `composeImage` has no recolour.

**Tests**
- `tests/figure/test_materials.cpp` has 73 tests over parsing, presets, eyes, OmniHair, legacy
  translation and lowering. 32 call `lower()`, and about 25 assert glTF JSON keys.
- Other material tests sit beside it:
  - renderer: `test_eyes`, `test_skin`, `test_export`, `test_material_bits`,
    `test_material_cache`, `test_materials_scatter`, `test_materials_diffuse_transmission` and
    `test_fv_model_material`;
  - the app: `materialLooks`, `skin` and `textureSlots`.
- The CPU BSDF tests (`test_bsdf_lobes`, `test_hair_bsdf`, `test_thin_scatter`) compile the Slang
  headers as C++. They check:
  - sampling against evaluation, NEE's every-lobe sum and the mixture pdf;
  - the GGX albedo fit, Fresnel, and furnace bounds;
  - the terminator and the softened diffuse.

  Phase M1 added chi-square, layered albedo and reciprocity.
- `evaluateMaterial`, the glTF-to-closure step, compiles as C++ since phase M1
  (`figure/tools/closure_probe`), with its texture arrays neutral.
- `fv_parity`'s `surfaces` step dumps only relief maps. Its `sweep` step (phase M1) measures factors,
  extensions and closures over the library.
- `render.capture` (phase M1) saves a linear image.

### What DAZ's MDL says the parser gets wrong

Read from `C:/Program Files/DAZ 3D/DAZStudio4/shaders/iray/daz_3d/` and from PBRSkin's brick graph in
`PBRSkin.dsf`. Iray Uber's own wiring is compiled into `dzirayrenderer.dll`, so the Uber rows are
inferred from the MDL.

- **PBRSkin scattering.** `pbr_add_volume` defaults `logarithmic_scatter_enable` to true, and the
  brick graph leaves it unconnected. So σs = −ln(SSS Color)/d, with d in cm.
  - `measuredCoefficients` reads it linearly, as SSS Color/d. For the default colour that is about
    17× too much scattering in red, and less in green and blue.
  - It matters in the Volume (Iray) mode; the measured mode ignores the file's medium.
  - Uber's `add_uber_volume` defaults the switch to false, so the linear law is right there.
- **PBRSkin's subsurface switches.**
  - The MDL applies absorption and scattering independently. `readSubsurface` needs both
    Transmission Enable and Sub Surface Enable; with only one on, it falls back to Jensen's
    coefficients.
  - PBRSkin is thin-walled exactly when Translucency Enable is off. The thin and volume modes
    respect that, but the measured mode forces transmission on.
- **SSS Reflectance Tint.** In the 4-Layer Uber graph it scales the base colour map; for Uber
  itself that is inferred. The lowering uses it only in the thin mode, on the scatter colour; the
  other modes drop it.
- **Metallicity.** PBRSkin's Metallicity Enable is unread: the metal layer is gated by it, and
  Makeup Metallicity only blends the metal's tint.
  - With Makeup Metallicity Enable on, the parser instead zeroes the metal outside the makeup and
    takes the makeup weight map as the metal map.
  - The lowering then drops `metallic.map` and emits a uniform factor. The cooker's `mr` pack
    writes a constant 255 in blue, so no metal map reaches the GPU.
- **Top coat.**
  - PBRSkin's Top Coat Enable is unread, so any nonzero Top Coat Weight makes a coat. Polina 9
    sets 0.25 on every surface with the coat off: her whole skin gets a coat at roughness 0.67,
    which also keeps the tight dual lobe out of the only coat slot.
  - The Top Coat Weight map is dropped: a lip-gloss preset coats the whole head.
  - PBRSkin's Top Coat Color, Reflectivity and Bump Weight are unread. Uber's Top Coat Color, IOR,
    Layering Mode (four modes) and curve parameters are unread too.
- **Dropped maps on channels that are read:**
  - Dual Lobe Specular Weight (CJ's `Skin_SLW.jpg`);
  - Reflectivity, Ratio, and Specular Lobe 2 Roughness Mult;
  - Dual Lobe Specular Roughness Mult and Translucency Weight;
  - Top Coat Roughness, Glossy Layered Weight and Glossy Reflectivity.
- **Channels not read at all:**
  - PBRSkin's Bump Enable (the bump is baked regardless);
  - Diffuse Roughness, Oren-Nayar in Iray;
  - Makeup Roughness Mult;
  - specular occlusion (metallic flakes are read since 2026-11-04: `FV_materials_flakes`, improvements.md);
  - Uber's Glossy Color (`specularColorFactor` is always white);
  - OmniHair's tip roughnesses.

  Presets also drop `image_modification` (scale and offset of a map), which CJ's Skin Shine MATs
  set.
- **Base Mixing.**
  - Weighted mode is Iray's `normalized_base`, a mix of diffuse and glossy without Fresnel. The
    parser reads it as layered and takes Glossy Layered Weight first, so a Weighted surface whose
    layered weight is 0 loses its gloss.
  - Spec/Gloss mode ignores Glossy Specular, the colour F0.
- **Squared roughness.** Roughness Squared and Glossiness Squared are unread, and all roughness is
  taken as perceptual. Both default to true, which means the same thing, so this matters only for
  files that turn them off.
- **Emission.** Watts convert at 683 lm/W, while the file's Luminous Efficacy channel (default 15) is
  unread. `temperatureTint` makes 6500 K white, where Iray multiplies by `math::blackbody`.
- **Presets that switch shader** (CJ's, Polina's and Leyla's MATs set `PBRSkin.dsf#PBRSkin`) are
  applied as id-only overrides: `parseOverrides` reads only `scene.animations`, so the url is
  ignored. The old shader's channels survive and can mislead detection.
- **OmniHair** reads only part of its channels: the Hair Dye layer (a diffuse lobe, `Highlight Weight`
  and its root and tip maps, sampled by each strand's scalp UV), the roughness root to tip blends,
  cuticle and IOR are unread. The MDL it calls is at `assets/daz-studio/shaders/iray/OmniSurface/OmniHairBase.mdl`,
  and the brick that wires it is in `OmniHair Root-Tip Blend.dsf`; the root to tip colour blend and
  the absorption follow them.

## Target

**One material, OpenPBR 1.1.1** (`fv::mat::Material`), the record every format lowers into:
- the 43 OpenPBR inputs: base, specular, transmission, subsurface, coat, fuzz, thin film, emission,
  and geometry (opacity, `thin_walled`, normals, tangents);
- texture slots and their UV transforms;
- a version tag.

The OpenPBR layer tree, with its albedo-scaling layering:
- fuzz over coat over a mix of metal and dielectric;
- the dielectric mixes glossy-diffuse, subsurface and translucent.

The things it brings that we lack:
- coat darkening and coat colour;
- F82 edge tint on metals (there since 2026-11-07 as `Material::edgeTint`, from a named metal);
- EON diffuse roughness;
- explicit thin-walled;
- subsurface as a radius and colour.

**Extensions, ours, where OpenPBR has no slot:**
- a second specular lobe (weight, roughness), shaped like 1.2's `specular_haze` (M6);
- the detail layer (normal, weight, roughness);
- hair as Chiang fibres (absorption at root and tip, β, strand rotation);
- the facts lowering takes from geometry (walk-through, a dense-medium bit, iris discs);
- the measured-skin distances as a subsurface preset, not a lowering mode.

**One closure in renderer-owned shaders** (`shaders/openpbr/`), evaluated in the path tracer's
megakernel with feature gates (M3, M4, M5). nvshaders keeps its BSDF for the rasterizer until M6.
The Chiang fibre closure stays as it is, selected by the hair extension.

**Lowering in, lowering out:**
- **DAZ:** `Surface` → `Material` replaces `Surface` → glTF. The DSON reader keeps the raw
  channels and the shader's identity.
- **glTF:** KHR → `Material`, by the published equivalences. Specular, sheen and clearcoat are
  mapped approximately (M10).
- **Importers (item 7):** FBX Phong and MToon arrive as PBR in the GLB, with raw values in
  extras.
- **Out:** `Material` → glTF KHR for other tools, plus `FV_materials_openpbr` carrying the whole
  model, so our own files round-trip (M11).

**Edits** stay one key set across figures and models, named for what they change, and apply to
the `Material`. On a figure that is what most numeric keys do today, overriding the lowering's
output. Colour, makeup, tone and the maps still act on the DAZ inputs. DAZ parameters that had no
key get one (M9).

## Phases

### M0: read DAZ faithfully (M *est.*)

Each fix is in today's lowering and pays on its own. Most change looks, so each goes in as its own
commit with the surfaces to look at.

- **Work:**
  - The scattering law, PBRSkin only (Uber's switch defaults off):
    - `logarithmic_scatter_enable`, on by default, so σs = −ln(SSS Color)/d in the volume mode;
    - absorption and scattering apply independently;
    - the measured mode respects thin-walled when Translucency Enable is off.
  - SSS Reflectance Tint on the base colour, as the 4-Layer Uber graph has it.
  - PBRSkin Metallicity Enable gates the metal; Makeup Metallicity blends only its tint.
  - A metal map that stays a mask:
    - new work in the cooker: `texcache.rs`'s `mr` pack takes a metal channel instead of a
      constant 255;
    - the same in `composeImage`;
    - the lowering emits the map.
  - Top Coat Enable; the Top Coat Weight and Roughness maps; PBRSkin's Top Coat Color and
    Reflectivity.
  - The maps dropped on read channels: Dual Lobe Specular Weight, Reflectivity, Ratio, Specular
    Lobe 2 Roughness Mult, Translucency Weight, Glossy Layered Weight, Glossy Reflectivity (Dual
    Lobe Specular Roughness Mult has no map in PBRSkin's graph). In today's two lobes they become
    map multipliers the cooker packs (M7 decides which).
  - Glossy Color as `KHR_materials_specular` colour; Makeup Roughness Mult; Bump Enable.
  - Base Mixing:
    - Weighted reads Glossy Weight and Diffuse Weight. Iray mixes them without Fresnel, which
      today's BSDF can't do, so M0 approximates it and M2's closure carries it exactly.
    - Spec/Gloss reads Glossy Specular as the F0 colour.
  - Roughness Squared and Glossiness Squared, for files that turn them off.
  - Emission: Luminous Efficacy for watts; 6500 K through a blackbody tint relative to D65.
  - Presets that name a new shader reset the surface to that shader's definition before their
    values (the `url` the character-load path already resolves). Presets read
    `image_modification` scale and offset.
  - Keep the shader's identity on `Material` (`uber_iray`, `daz_brick` with its module) for M3.
  - Left for M2's closure, which has the lobes: Diffuse Roughness (EON), specular occlusion.
    Metallic flakes went in on their own on 2026-11-04 (`FV_materials_flakes`).
- **Tests:** a fixture per rule in `test_materials.cpp`, written from the MDL formula.
  `MakeupMetallicityIsMetalOnlyWhereTheMakeupIs` is rewritten to DAZ's behaviour. The cooker's
  metal channel gets a `texcache.rs` test.
- **By eye:**
  - Polina 9: no coat on her skin, and with makeup, skin rather than bronze.
  - CJ's lip-gloss preset: only the lips.
  - Volume (Iray) skin against the measured one: less red bleed.
  - One emitter in watts.
- **Exit:** every channel DAZ's MDL reads for the PBRSkin and Uber content in the library has a
  reading, or a line in `docs/improvements.md` saying why not.

### M1: oracles (M *est.*)

A migration that changes looks on purpose needs numbers that say what changed and where.

- **Work:**
  - `evaluateMaterial` compiled as C++, as the BSDF headers are. It samples texture arrays, so it
    needs shims for `Texture2D`, `SampleGrad` and `SampleLevel`. Each lowered material's closure
    becomes a CPU fixture: albedo at a set of angles, per lobe.
  - A library sweep as an `fv_parity` step, which already loads figures. It parses and lowers every
    surface of the real library, with counts by shader and mode, rules hit and dropped channels.
    It runs on request, with a baseline kept in `assets/.cache` as `libraryAudit` keeps its own.
    `fv_parity`'s `surfaces` step grows to dump factors and extensions.
  - `render.capture {path}`: a linear `.hdr` of the converged still through the host. `fv.py`
    gets `capture()`, so a scene can be compared by numbers per region.
  - BSDF test upgrades: chi-square sampling tests, layered albedo ≤ 1 for coat, sheen and
    iridescence over a base, reciprocity where the model claims it.
- **Tests:** the new tests themselves pass on today's closure. They are the baseline that M2's
  changes are read against.
- **Exit:** a change to the closure or to the lowering shows up as numbers before anyone looks.
- **Done 2026-10-30:**
  - `figure/tools/closure_probe` compiles the evaluator and BSDF as C++, textures neutral (a map's
    factor is measured, not its pixels, which only the cooker reads). Fifteen real materials are held
    in `tests/figure/data/closure_baseline.json` (`MaterialClosure.TheBaselineHolds`), which lists
    every number a change moved; `FV_UPDATE_CLOSURE_BASELINE=1` rewrites it.
  - `pnpm library:materials` sweeps the library in under two minutes, keeping
    `assets/.cache/material-sweep-baseline.json`. A second run moved 0 surfaces.
  - `render.capture {path}`, with `capture()`, `read_hdr` and `region_mean` in `scripts/fv.py`. Not
    run against a real render yet: the host's side is tested on a fake renderer and the reader on
    hand-written files and one real `.hdr`.
  - `BsdfLobes.SamplesFollowTheReportedPdf`, `.ALayerOverAWhiteBaseAddsNoEnergy`,
    `.ALoneLobeIsReciprocal`.
  - Added 2026-11-11: `pnpm library:slice -- <library file> [--surfaces A,B]` (or `--gltf <json>`)
    draws each surface from the same probe in a second or two, no render: `sheet.png` in
    `assets/.cache/slices/` with a ball under one light, a ball under a white furnace and the BRDF
    slice (theta_h across, theta_d down, a fixed log scale), and below, each lobe's slice; `.pfm`
    files beside them hold the values (`figure/tools/material_views`, fv_parity's `slice` step).
- **What the oracles found, for M2 to read:**
  - **A bug, fixed:** sheen's V-cavity flip reused the `xi.z` that had just chosen the lobe, so at some
    views it always flipped (nvpro_core2 94c7566).
  - **Today's mixture isn't energy conserving:** over a white base it gains up to 2.6% (a coat at a view
    cosine of 0.6) and 1.4% with no layer. The test's 1.03 ceiling records this; M2's should be lower.
  - **A metal isn't reciprocal:** `ggxMultiScatterFactor` reads the view alone, about 5–8% near grazing
    at alpha 0.09. Lone Lambert and GGX lobes are.
  - **The library is mostly Iray:** of 19,833 surfaces, 16,702 are Iray Uber, 623 PBRSkin, 1,497 DAZ
    Default, 614 UberSurface, 31 AoA and 366 unclassified (`Shader::eLegacy`: strand hair's shader,
    transition and hairline surfaces). So M2's mapping and M3's Uber lowering carry most of the
    library. No surface's albedo at a view along the normal is over 1.017.
  - **Authored channels nothing reads,** counted where they hold a value or map, are in the report's
    `dropped`. Those with the most maps, for M2's lobes: Iray's Top Coat Color (534 mapped), Top Coat
    Bump (367), Diffuse Overlay Weight (270), Metallic Flakes Weight (249), Metallic Flakes Color
    (187), Diffuse Roughness (145); PBRSkin's Ambient Occlusion Weight (243). Displacement Strength
    (716 mapped) is outside this plan; since 2026-11-07 it is shaded as a height under the bump where
    the surface has no normal map (falcor-ideas.md). A channel read only under a switch counts as dropped while the
    switch is off, so a count is an upper bound.
  - **A loader bug, fixed:** a file name outside the system's code page threw in the folder listing, so
    an item with such a morph would not load (MantaMade's M7UP Top, `Reina_Xiāo_Body_Morph.dsf`).
  - **What doesn't load:** 60 of 2,767 files. 58 have no geometry or scene to show, and two name
    data files that aren't installed.
  - **Not swept:** the 17,389 material and hierarchical material presets, and 1,261 shader presets. A
    preset names no item, so it has no surfaces of its own. M3 needs a way to read them.

### M2: the OpenPBR closure in the path tracer (L *est.*)

- **Work:**
  - `shaders/openpbr/`: Adobe's openpbr-bsdf (Apache-2.0, a Slang target, LUT energy
    compensation) vendored if it compiles in our Slang and passes M1's tests (M3); otherwise our
    own, from the spec.
  - Closure: eval, sample and pdf for the layer tree, coat darkening, F82, EON, fuzz.
  - The lobe-mixture NEE and MIS rebuilt on it.
  - `getShadowTransmission` on the same closure, no longer a hand-written copy.
  - The DLSS-RR guides from its albedos.
  - Fed from today's `GltfShadeMaterial` through a KHR → OpenPBR mapping inside
    `evaluateMaterial`, gated to the path tracer (the raster calls the same function). All
    content renders through it without new data.
  - The mapping covers every extension the row carries:
    - the KHR ones, including the unratified `KHR_materials_scatter` and `diffuse_transmission`;
    - `FV_materials_subsurface`, `_detail` and `_hair`;
    - spec-gloss, unlit, retroreflection and `EXT_DLSS_NR`.
  - Behind `ptMaterialModel` (`gltf`, `openpbr`); the Render tab offers it.
  - The second specular lobe, as an extension lobe in the closure, so DAZ skin isn't worse than
    today's fold.
  - Subsurface keeps today's random walk: OpenPBR's subsurface enters the volume as our
    transmission-plus-medium does. Hair keeps Chiang.
- **Tests:** M1's furnace, chi-square and layered bounds on the new closure. The KHR mapping is
  checked against its published equivalences: dispersion, emission, IOR, volume, iridescence and
  anisotropy exact; specular, sheen and clearcoat within stated bounds.
- **Measure:**
  - The trace's cost at 4K on the harness scene: the new closure against the old, in an
    interleaved A/B.
  - Budget: no more than 10% on the still's trace *est.*
  - Register pressure across `TraceRay`, the pipeline roadmap's open item, read from the capture.
- **By eye:**
  - The dressed figure under both settings, still and moving.
  - Look for skin's sheen, nails and lips under a coat, and eyes.
  - Also SheenChair (`samples/khronos`), and a Khronos clearcoat sample, which is fetched for this
    since none is in the repo.
- **Exit:** the owner picks the OpenPBR closure as the look, or names what is wrong. The switch
  then defaults to `openpbr`.

#### What M2 measured (2026-10-30)

The code is gone from the tree since step 1: renderer fade2c5 and bd69d8b hold it last, should it be read
again.

**Built, behind `ptMaterialModel`, default `gltf`:** Adobe's closure vendored unchanged, today's row
mapped onto it, DAZ's tight lobe beside it (M7), `getShadowTransmission` on its shadow weight, emission
under the coat in both the BSDF hit and the light sample, dispersion by per-channel wavelength bands.
Passes M1's chi-square and weight tests, and its energy stays within 1.005 (today's: 1.026; 1.0126 with
the tight lobe). No non-finite pixels and no validation errors on a dressed figure, DLSS frames included.

**Not built:** DLSS-RR guides from the closure's albedos (the formula stays: fed from the same row, and RR
puts back the albedo it took off, so an error in it costs detail, not colour). Emission's scale leaves out
coat darkening and fuzz (a coated emitter is up to 20% too bright). The by-eye comparison hasn't happened,
because at this cost the switch isn't one a look should be picked on.

**Cost.** 4K, DEX Polina 9 with the M7UP Top, 8 bounces, one status read every few seconds, a stream
client connected. Today's closure: 35 ms/sample.

| Build of the OpenPBR variant | ms/sample | Ratio |
| --- | --- | --- |
| As it is | 350 | 10x |
| Its tables in a buffer, not `static const` arrays | 348 | 10x |
| Its structures by reference (`__constref`), not by value | 356 | 10x |
| Compiled in, **never run** (`openPbrHere` false at run time) | 380 | 10.7x |
| `[noinline]` | 662 | 19x |
| `[noinline]`, **never run** | 430 | 12x |
| Its feature gate off: dispersion | 190 | 5.4x |
| Off: dispersion, metallic | 178 | 5.1x |
| Off: dispersion, sheen and coat | 134 | 3.8x |
| Off: dispersion, translucency | 101 | 2.9x |
| All four gates off (no coat, metal, sheen or transmission) | 54 | 1.6x |

- **The closure's math isn't what costs.** Code that never runs costs as much as code that does. On the CPU
  the closure is 2-3.3x today's per vertex (about 1 us against 0.3-0.5 us).
- **Most likely register pressure (not confirmed; it needs a driver-level view):** a shader's register
  allocation is sized by its peak, so code that never executes still lowers how many threads run at once.
  It fits the table: the gates' savings aren't additive, and `[noinline]` still pays when never called.
- **Feature gates can't reach the budget:** even with all four off it is 1.6x, and that build can't render
  the content.
- **Cold build:** as a specialization constant in the embedded shaders, the closure took the default
  path tracer's cold build from 19 s to 36 s, and with both warm-ups the app's first answer past the 30 s
  its watchdog allowed: "the renderer is not answering" after a relink or a cache clear. So it is a shader
  macro now (`USE_OPENPBR`, a variant compiled from source): the embedded shaders don't hold it. Switching to
  `openpbr` takes about 90 s the first time, on the app's thread; `/stats` says `buildingPipeline` meanwhile,
  and the watchdog waits for that. Slang's optimizer (`-O2`) takes over 9 minutes on the shader; its effect on
  the cost wasn't measured.

**Measuring this:** a session with no stream client is capped at 10 fps, so anything under 100 ms/sample
reads as 100 (`fv.Session(stream=True)` lifts it). An early A/B at 720p reported +2.8% that way, which was
the cap and not the closure. A status read costs a frame about 60 ms: read rarely.

**The ways on, for the owner:**

1. **Adobe's closure in a callable shader,** to keep its registers out of the path tracer's. Unproven, and
   ray-query pipelines have no callables, so it may not cover DLSS frames.
2. **Our own compact closure from the spec** (M3's "our own otherwise"). A bigger job, and the tests above
   carry over.
3. **Today's closure with OpenPBR's improvements in it:** coat darkening, energy compensation. The cheapest,
   but it gives up OpenPBR as the closure, and M3 onward would need rethinking.

### M3: the material record (XL *est.*)

- **Work:**
  - `fv::mat::Material` in the figure library: OpenPBR parameters, the extensions, texture slots
    with transforms, and a version tag.
  - `MaterialRecord::payload` becomes it. The record's `TextureTable` stays.
  - Residency's derivations move from extension names to fields:
    - feature bits;
    - sRGB slots;
    - walk-through and the TLAS flags;
    - tangents.
  - A new GPU row, `OpenPbrShadeMaterial`. Every reader of the old row moves to it: the fifteen or
    so sites listed under today's code.
  - The texture slots are widened (D17), with a size static_assert.
  - DAZ: `Surface` → `Material` replaces `lower` → glTF.
    - The cooker bakes stay where they need image statistics (iris and tone in Oklab) or merge
      layers (makeup, layered images).
    - The specular fold goes. Lobe 2 and the coat each have a slot.
    - Skin modes become integrator choices over one description: measured or volume
      distances, thin preview or walk.
  - glTF import: KHR → `Material` at import (M10), so the shader's mapping from M2 is deleted.
  - Models: the source `tinygltf::Model` stays on the prop for export; edits apply to the
    `Material`.
- **Tests:**
  - `test_materials.cpp`'s glTF-key assertions are rewritten against `Material` fields; each rule
    keeps its intent. The other material tests listed under today's code follow.
  - Retained-scene oracle 4 compares `Material` payloads; oracle 5 counts the new feature bits.
  - M1's sweep shows the same counts, except where a rule changed on purpose.
  - The CPU closure on M2's mapping and on M3's lowering agrees per material within M1's bounds.
- **Measure:** a wear's material sync and a dial's material refresh against today; the material
  row's size; the GPU memory of the material table on the harness scene.
- **By eye:** the scene from M2, which should look the same as M2's `openpbr` setting; a DAZ
  figure with the top coat and dual lobe now unfolded.
- **Exit:** no `tinygltf::Material` in the retained scene; glTF is import and export only, for
  materials too.

### M4: edits, the panel and scene files (L *est.*)

- **Work:**
  - The keys in `edits_json.cpp` become OpenPBR's quantities under stable names (M9). Existing
    keys keep their names and map onto the new parameters.
  - New keys:
    - the second lobe's weight and roughness;
    - coat colour and IOR;
    - translucency and SSS colour and radius;
    - refraction weight, IOR, colour and roughness;
    - emission in nits;
    - the hair fibre's β on its own, which today moves only through roughness.
  - Figure-only and model-only lists are rebuilt from what each source can carry.
  - The Material panel: sections for the new keys, `gltf` named in `SHADERS`, ranges equal to the
    renderer's.
  - Protocol 15 between the app and the renderer. Scene files keep their keys (`SCENE_VERSION`
    stays 2 unless a key changes meaning), and a file from before reads as before.
- **Tests:** `applyValue` for each new key; a scene file saved before M4 restores the same values;
  undo of each new key; models refuse what they can't carry, with a notice.
- **By eye:** each new slider on a G9 face and on a glTF model.
- **Exit:** every OpenPBR parameter a DAZ surface sets can be edited, and saved.

### M5: export (M *est.*)

- **Work:**
  - `Material` → glTF KHR for other tools. The drafts (`KHR_materials_coat`, `_fuzz`,
    `_diffuse_roughness`) are used only once ratified (M11).
  - `FV_materials_openpbr` carries the full `Material`, so our own files round-trip.
  - Figure GLB export composes iris, tone and tint in `composeImage`, as the cooker does, and keeps
    fabric through the detail extension.
- **Tests:** export then import gives the same `Material` (our files); a KHR-only reader gets the
  documented fallbacks; the Khronos validator on exported files.
- **Exit:** an exported scene reopens identical; a figure GLB opened elsewhere keeps its colours.

### M6: the rasterizer (M *est.*)

- **Work:** the raster evaluates from `OpenPbrShadeMaterial`, through a Khronos-style approximation
  of the same parameters. The PT stays the reference. The listed disagreements go: the clearcoat's
  F0, emission under the coat, sheen weighting. nvshaders' BSDF changes are offered upstream or
  retired.
- **Tests:** the raster's directional albedo per material against the PT closure's, within stated
  bounds, on CPU fixtures.
- **By eye:** Real-time against RTX on the same scene.
- **Exit:** one row, two evaluators, with their differences written down.

## Decisions for the owner

| # | Decision | Recommendation |
| --- | --- | --- |
| M1 | MDL: run DAZ's Iray shaders through the MDL SDK, use the SDK as an offline reference, or neither for now | **Neither for now.** Uber's channel mapping is inside DAZ Studio's plugin, the files may not be copied, the SDK is 117 MB with no SPIR-V or Slang back end, and Iray parity is not the target. Revisit as a dev-time reference if a semantic question can't be settled from the MDL source |
| M2 | OpenPBR version: 1.1.1 (released) or track 1.2 (haze, `emission_weight`, specular weight no longer bends refraction) | **1.1.1 with a version tag;** 1.2 when released, through its converter. The second lobe takes 1.2's haze shape now |
| M3 | The closure: Adobe's openpbr-bsdf or our own from the spec | **Adobe's,** vendored into our shaders, if its Slang target compiles here and passes M1's tests in M2's first week. Our own otherwise. It has a C++ target, so it tests as our BSDF headers do |
| M4 | Where the closure lives: renderer-owned shaders, or nvshaders | **Renderer-owned** (`shaders/openpbr/`). nvshaders is tracked upstream and already carries 688 changed lines of ours |
| M5 | One evaluator with feature gates, or generated code per material | **One evaluator.** A new variant costs 3–13 s of driver build cold. This removes item 9 as a prerequisite of item 8 |
| M6 | The layering: OpenPBR's albedo scaling, or keep the view-weighted mixture with new lobes | **OpenPBR's,** with coat darkening on. A mixture can't tint or darken under a coat |
| M7 | DAZ's dual lobe: a second specular lobe (extension), or keep the fold into specular plus coat | **A second lobe,** shaped as 1.2's haze. Top coat and dual lobe stop competing for one slot. In M0's glTF lowering the fold stays |
| M8 | Iray's top coat colour (it tints the coat's reflection, with no absorption below). **Reversed 2026-10-30, see "The coat's colour": it tints the reflection, as DAZ's MDL does** | **OpenPBR's `coat_color`** (absorbing), with Iray's colour as the absorption's colour. The Weighted and Custom Curve modes are approximated by coat IOR from the curve's F0. Physically consistent, not Iray's look |
| M9 | Edit keys: keep today's names mapped onto OpenPBR, or rename to OpenPBR's | **Keep the names.** Scene files and the journal keep working; new keys use OpenPBR's names |
| M10 | glTF clearcoat into OpenPBR: `coat_darkening` 1 (physical) or 0 (as Khronos viewers show it) | **1,** the physical target. Coated glTF models darken slightly under the coat |
| M11 | Export: KHR only, KHR plus `FV_materials_openpbr`, or wait for the drafts | **KHR plus `FV_materials_openpbr`** now; the drafts once ratified |
| M12 | Bump: evaluated in the shader, or baked into normal maps as now | **Baked, as now.** Bump in the shader makes a strength edit instant but costs a texture fetch and derivatives per hit; a later item |
| M13 | Refracting corneas (thickness and IOR on eye shells) in item 8 | **Not in item 8.** M3's explicit thin-walled flag makes it possible; it stays the lighting audit's item |
| M14 | Calibration reference: physics and the owner's eye, or Iray renders from DAZ Studio | **Physics and the eye,** with M1's numbers. An Iray reference set only if the owner wants to render one |

## Risks

- **Every look changes.** Coat darkening, energy compensation and EON move every material a little.
  M2's switch keeps both closures until the owner picks. M1's numbers say where each change lands.
- **Trace cost.** A layered closure evaluates more per hit, and the trace is 9 ms of a moving 4K
  frame. Measured in M2 against a budget; the feature gates keep unused layers out of the code
  only once the optimized shader runs (item 9).
- **The spec is moving.** OpenPBR 1.2 changes looks, and implementations disagree where the
  spec is ambiguous. The version tag and Adobe's tracking of the spec limit the drift.
- **Inferred Uber semantics.** Iray Uber's wiring is in DAZ's plugin, so M0's Uber rules rest on
  the MDL plus inference. Each is a fixture that can be changed if DAZ Studio's "Compile MDL"
  output or a Shader Mixer conversion shows otherwise.
- **The row's readers.** About fifteen shader sites read the material row directly. M3 has to move
  them all, with M1's CPU fixtures and the Khronos samples as the check.
- **Scope.** XL as a whole. Each phase is a stopping point: M0 and M1 pay without the rest, and
  M2 can stop at a switch.

## Where this comes from

- **Read from the code:**
  - `figure/dson/materials.cpp`, `channels.cpp`, `material_preset.cpp`, `legacy_materials.cpp`
    and `figure/scene/graph.hpp`;
  - `figure/materials/lower.cpp`, `lobes.cpp`, `surface.hpp` and `edits_json.cpp`;
  - `figure/gltf/gltf_build.cpp`, `export_glb.cpp` (`composeImage`) and `figure_loader.cpp`;
  - the cooker, `src-tauri/src/texcache.rs`;
  - `src/scene_retained.hpp`, `scene_residency.cpp`, `scene_material_bits.hpp`,
    `gltf_material_cache.cpp` and `scene_feature_detection.cpp`;
  - `src/fv_materials.cpp`, `fv_model_material.cpp` and `fv_host_looks.cpp`;
  - `shaders/gltf_material_eval.h.slang`, `gltf_scene_io.h.slang`, `gltf_pathtrace.slang` and
    `hair_bsdf.h.slang`;
  - nvshaders `bsdf_functions.h.slang` and `pbr_material_types.h.slang`;
  - the tests listed under Tests, and the app's Material panel components.
- **DAZ's shaders, read in place, not copied:** `irayubermaterial.mdl`, `pbr_skin.mdl` and
  `fiber_chiang_hair_fur.mdl` under the DAZ Studio install. Also the brick graphs in
  `PBRSkin.dsf` and `4-Layer Uber PBR MDL.dsf`, and the channel values in CJ Evangeline's,
  Polina 9's and Leyla 9's files.
- **Checked:** a separate read of this plan against the code and the MDL corrected it before
  commit (the top coat's reach, the scattering ratio, how edits apply, the row's readers).
- **From the project's record:**
  - [lighting-audit.md](lighting-audit.md), [improvements.md](improvements.md),
    [unreal-ideas.md](unreal-ideas.md);
  - [slang-modules.md](slang-modules.md) for the variant build times;
  - [fork-boundary.md](fork-boundary.md);
  - the retained-scene plan's D17 and D21;
  - the importer plan's I9.
- **From the web, to check when building:**
  - OpenPBR 1.1.1's nodedef and changelog, and its open 1.2 work;
  - adobe/openpbr-bsdf's README (licence, Slang target, limitations);
  - the MDL SDK's back ends and licence;
  - Khronos' OpenPBR-alignment drafts (`KHR_materials_coat`, `_fuzz`, `_diffuse_roughness`,
    `EXT_materials_specular_edge_color`).
- **Estimated:** every size and the M2 cost budget. Nothing was built, timed or rendered for this
  plan.
