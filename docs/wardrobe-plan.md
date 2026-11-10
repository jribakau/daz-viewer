# Clothing and skeletons: one common layer

Asked for on 2026-11-08. In the user's words: "maybe we should create our bespoke clothing and skeleton system. Right it would
pretty much just be genesis but with time we could improve it how we see fit while making it ever more compatible with more
formats and props", and then "yeah, sounds great. Flag any obvious improvements or bugs you encounter along the way with our
current system". The user chose, from the proposal in that conversation:
- a common layer that every clothing and skeleton format converts into, with one fitter that puts it on any figure;
- it starts out much like Genesis and is ours to change from there;
- DAZ figures keep loading as they do today: the layer sits between formats and does not replace Genesis;
- nothing derived from Genesis meshes or weights ships with the app. Maps and converted garments are computed at runtime from what
  the user has installed, and are kept only in the user's cache.

**Changed by the user on 2026-11-09 and 10:**
- **Blender is out for now.** "Let's forget blender for now." glTF, VRM, FBX and Mixamo rigs are not in this plan.
- **No body mod.** "I won't use cbbe body." Nothing here may need a Skyrim body mod installed. A mod body is used when it is
  there, and never required.
- **Nothing licensed ships.** "The app that I'll ship, I don't want it to have any licensed assets besides our stuff maybe."
  The flow to serve: install Genesis 9, download a Skyrim outfit, wear it on Genesis 9.
- **Genesis 9 stays the reference.** A reference body of our own was asked for, the plan was rewritten around one, and it was
  dropped: "Genesis 9 stays the one reference". "The design" records what was weighed.

The fixes in step 0 come from a read of the code on 2026-11-08:
- seven readers, one per part of the system;
- a skeptic for every flagged item, trying to refute it: 46 of the 47 flags held up;
- a review of the plan through four lenses (accuracy, sequencing, design, completeness), whose corrections are folded in.

Every number marked *est.* is an estimate until a step measures it. Paths are under `native/vk_gltf_renderer/` unless they start
with `src/lib`, `src/components`, `src-tauri`, `docs/` or `scripts/`.

**How this file is laid out:** where the plan stands, the design, the steps left, the decisions, and last the record of what is
built (the code as it was read on 2026-11-08, then steps 0 to 3 with their numbers).

## Where it stands (2026-11-10)

| Step | What | State |
|---|---|---|
| 0 | Fixes found while mapping | Built, awaiting a look (0g2 on 2026-11-10). Left: 0p2, Hard |
| 1 | Worn items follow every joint of the figure | Built, awaiting a look |
| 2 | The skeleton spec (`figure/rig/`) | Built: 2a behind shims, 2b readers moved. Awaiting a look |
| 3a | Maps between Genesis types, through Genesis 9's clone morphs | Built |
| 3b | Fitted maps, for bodies with no clone morph | Built. Gate met on CBBE, 3BA and the game's own bodies |
| | Skyrim's direct fit: cloth sunk into the body | Built (renderer a672b7f, c3dffe0) |
| **4** | **Garments as addresses** | **4a and 4b built 2026-11-10** (clothes and boot shafts between any two mapped Genesis types, behind the Fit switch), **4c (strand roots), 4d (grafts across topologies) and 4e (rigid parts move with what they sit on)**, awaiting a look. Left: what 4a's notes list |
| **5** | **Weights on our skeleton** | **Built 2026-11-10** (cloth on the skin takes the body's weights, Skyrim outfits and boot shafts too; the bones' tears mended; the chain transfer), awaiting a look |
| 6 | The layer by default | After 4 and 5 |
| 7 | Converters: Skyrim's other bodies, hard pieces, TriAx, VaM | **Hard pieces, a Skyrim outfit as cloth (quads, pin map), and a Skyrim outfit through its whole body's map, built 2026-11-10**, awaiting a look. The rest after 6 |
| 8 | Growing the skeleton | One step each |

The renderer exe was relinked on 2026-11-09 at 21:54 by another session's build, after c3dffe0: steps 0 to 3b and the
direct-fit fix are in the app (the fix shows on Helga's dress on Genesis 9, at the waist, hips and crotch). Another session's
build on 2026-11-10 at 08:04 took in step 4's work (renderer 7639073 to 395477f; protocol 56). Step 5 and the hard pieces
(renderer b067d10 to a03cb95), 0g2 and the Skyrim items (517aaff, 1a6ea24, 5f801a2, 56ec95d, 99ffcdc) are in the exe another
session built on 2026-11-10 at 10:39 (it holds 99ffcdc's text; nothing of them has been looked at in the app). 4c, 4d,
4e and step 5's chain transfer are not in the app until the next `pnpm renderer:build`.

## Context

What was asked, in order:
1. **Skyrim SE outfits on Genesis figures.** Done 2026-11-08, both awaiting the user's look:
   - `figure/nif/`, worn through the cross-generation fitter (renderer f2adbe1, app 9b5ced7);
   - Skyrim mod archives installed into the Library (`src-tauri/src/skyrim.rs`, app 811764f, renderer e605158).
2. **"How can we improve the figure matching with clothes?"** The answer was that the outfit should be translated into something
   the body understands: every garment point gets an address on the body, its weights come from the body, and it follows the
   body's morphs.
3. **This plan:** a common layer for that translation, so each format needs one converter in and one fitter takes anything onto
   any figure.

**Approach.**
- **Step 0** fixes what is wrong today, in the code that stays. None of it waits for the layer.
- **Step 1** makes worn items from another generation follow every joint of the figure. This was the biggest visible bug, and it
  needs no spec.
- **Step 2** writes down the skeleton every rig maps into.
- **Step 3** maps each body type onto one reference body, Genesis 9's base. For Genesis types that is nearly free, because
  Genesis 9 ships clone morphs of every older Genesis. Skyrim's bodies take a fit.
- **Steps 4 to 6** store garments as addresses on that body, give them the target's weights, and make the layer the default.
- **Step 7** brings Skyrim's other bodies and the older formats in. **Step 8** grows the skeleton.

The old fitter stays, as the direct fit for what has no body to map through, and as the fallback elsewhere (rule 8).

## The design

### The reference is Genesis 9's base, and why not a body of our own

A reference body of our own was asked for on 2026-11-09, the plan was rewritten around one, and it was dropped the next day
(decision 3). What was weighed, so it isn't weighed again:

**What our own body would have bought:**
- the layer without Genesis 9 installed. In the user's flow every user installs Genesis 9, so this is nothing;
- reference data (regions, landmarks) that can ship, and tests on the real body. A help in development, not on screen;
- a body we own to hang new joints on (step 8). They can be derived from Genesis 9 on the user's machine;
- a base for a figure of ours to draw.

**What it would have cost:**
- a Hard step before any garment work;
- one fit under every Genesis map, which is a projection with no solve today (*est.* 1 to 2 mm added);
- two fits chained between a Skyrim body and Genesis 9, where there is one.

**A figure of ours to draw fails on looks, not on code.** The app aims for photorealism. No body found is both photoreal and
free to ship (looked at 2026-11-09):
- MakeHuman (CC0): shippable, and dated. The user: "makehuman looks really shitty";
- MHR (Meta, Apache 2.0), CharMorph's Vitruvian and Blender Studio's base meshes (CC0): shape only, no skin, eyes or face;
- MetaHuman: photoreal, and Epic says it may be used with any engine since Unreal 5.6. Its EULA was not read, so whether an app
  may bundle one is unknown. Its face rig is its own system;
- Renderpeople, Eisko and other scans: attribution-only, non-commercial, or "royalty free", none of which lets an app ship them.

A figure of ours would need skin, face and eye assets of scan quality that we own. That is its own project if the user ever asks.
Until then the app ships no body, and draws only figures the user has installed.

### Rules

1. **One joint table.** Every rig maps into it, and nothing else names joints. The tables the record lists ("The code as it was
   read") became attributes of its joints, or alias tables into it, in step 2.
2. **The rest convention is DAZ's,** already shared: identity world rotation at rest, axes in `orient`, cm, Y up. A rig with bind
   rotations has them baked into `orient` at import, as VaM's are re-based at read. The rotation-order formula is written as a
   formula and checked against a DAZ export before the table is frozen.
3. **A map is topological.**
   - It takes a vertex index to an address on the reference, one per topology.
   - A Genesis type's map comes from its clone morph. A Skyrim type's comes from a fit.
   - A garment's offsets are measured against the body it was authored over: the carried body at its BodySlide preset for Skyrim,
     the G8.1 base for G8.1 items.
   - Another body of a mapped topology (another preset) is a per-vertex residual from the mapped one.
   - A carried body that is a cut subset of a full body is matched to it, by UV where they share a layout and by position where
     not. One that matches nothing takes the direct fit.
   - A reference region a type lacks (the head, and the hands and feet of a CBBE body without their nifs) is marked unmapped, and
     nothing addresses there.
4. **The reference body is Genesis 9's base,** read from the user's library. If it isn't installed, the layer is off and the old
   fitter runs. Another reference later means remaking the cached maps and garments; their keys make that automatic.
5. **The fit is non-linear; following stays linear.** Addresses and offsets are decoded onto the target once, at wear. Morph
   following stays a translation through a `SurfaceBinding`, so `MorphSet`'s incremental sums keep working.
6. **Weights are conditioned, not smoothed.**
   - Inside the clearance band (*est.* 3 cm), a vertex takes the target body's weights and dual-quaternion share at its decoded
     address, so it skins as the skin under it does.
   - Authored weights are kept for loose parts and the item's own bones (skirt, cape, hair, hung as children of spec joints),
     chain by chain. Where a target joint along a chain has no source counterpart (Skyrim's spine4 and neck2, G9's side twists
     from a G8 chain), that chain's weights are transferred.
   - A loose vertex takes one side's limb plus their common parent, never both legs: averaged thigh transforms in a stride go
     near-singular, and the inverse skins drop the vertex (`skin.cpp:14-21`).
7. **Nothing derived ships, and nothing derived is committed.** Maps, bindings and converted garments go only under the user's
   cache (`setBindCacheDir`). Unit tests use synthetic bodies. Checks against the library print numbers and save nothing. The app
   ships no licensed assets at all (decision 13).
8. **The old fitter stays, as two things.**
   - **The direct fit,** for what has no body to map through: a Skyrim outfit over skin it doesn't carry. This is a path that
     stays, not one that fades out, so it is kept as good as the layer where it can be (the push-out fix; hard pieces, step 7).
   - **The fallback,** and the A/B for the user's eye, until the layer covers footwear, strand hair, rigid props and grafts, and
     for users without Genesis 9's base.
9. **Converters record facts, not guesses:**
   - source rig and body type;
   - the wardrobe kind and the fit kind;
   - dForce or not;
   - biped slots.

   They are written at conversion, not re-derived from paths at every wear (findings 1, 4, 24, 40).

### Module layout

```
figure/rig/spec.hpp, spec.cpp         the joint table: ids, sides, parents, aims, regions, parts, twist placement, landmark flags
figure/rig/aliases/*.cpp              one alias table per rig family (Genesis 2/3/8/9, Skyrim, VaM)
figure/rig/identify.cpp               which rig family a skeleton is (replaces both generation detectors)
figure/bodymap/clone.*                Genesis types: G9's base with the type's clone morph, projected
figure/bodymap/fit.*                  types without a clone (CBBE, 3BA, UNP, vanilla): an embedded-deformation fit
figure/bodymap/regions.*              region labels from each body's own skin weights; non-skin surfaces left out
figure/bodymap/frames.*               each vertex's smooth frame, and a map's turns from the source's frames to G9's
figure/bodymap/cache.*                maps on disk, on bind_cache's infrastructure with their own folder and budget
figure/garment/format.hpp             the converted garment (below)
figure/garment/convert.*              any wearable LoadResult -> garment, against its body's map
figure/garment/decode.*               garment + target body -> fitted cage, SurfaceBinding, weights
```

`figure/wardrobe/fit/` keeps the old fitter. Its bone table has been a thin layer over `figure/rig/` since step 2.

### The map (`figure/bodymap/`)

Both kinds are built (3a, 3b); their numbers are in the record.

**Genesis types** (G1, G2F/M, G3F/M, G8F/M; G8.1 through G8's topology):
- The reference is G9's base with the type's clone morph at 1. It lies within millimetres of the source body's surface.
- Each source vertex's map is its nearest point on it, filtered by region and by normal agreement, and likewise the reverse. No
  solve.

**Skyrim types** (CBBE, 3BA, UNP/BHUNP, vanilla), which have no clone:
- an embedded-deformation fit of the reference, shaped by CloneGenesis8Female, onto the source, then the same projection;
- the source is a whole body where one is on the user's machine: an installed body mod, or the game's own body from its archives
  (step 7). Nothing of it ships (decision 13);
- an outfit's carried body is a cut of a whole body. It is matched to that body (rule 3) and mapped through its map;
- with no whole body at hand there is no map, and the outfit takes the direct fit (rule 8). That is the usual case under
  decision 11: Helga's dress carries skin under 9% of its cloth.

**For every type:**
- **Rest pose.** The reference, with its correctives as the app poses it, is posed into the source type's rest. The source is never
  posed into the reference's: its linear skin with no correctives collapses the shoulder. Garments are converted in their own
  rest pose and never reposed.
- **Landmarks.** Only spec joints marked as shared landmarks: limb joints along their chains, the feet along their length only. Not
  the pectorals, whose joints sit about 8 cm apart between G8 and G9 (`transfer.cpp:123-127`, `docs/improvements.md:891`).
  Surface landmarks (nipples, navel, crotch, armpit apex, gluteal fold) are vertex indices per known topology in a small table.
  That is numbers, not geometry, but whether it may ship is the user's call under rule 7. For clone maps the landmarks are a check
  only.
- **Regions** come from each body's own skin weights: strongest bone to spec region, one region per finger and toe, left and right
  breast and glute, with a border band allowed to match either neighbour. Surfaces that aren't outer skin are left out by surface
  group: eyes, lashes, mouth, teeth, tongue, and the genital and graft areas.
- **Frames.** Each map records, per vertex, the rotation from its body's smooth vertex frame to the unmorphed G9 base's.
- **Cache key:** the type's base cage, the reference's content, the clone file's content, and the SHA of `figure/bodymap/*` (its
  own CMake entry list, as `figure/CMakeLists.txt:14-26` does for the bind cache).

### The garment format (`figure/garment/format.hpp`)

**Per item:**
- the source rig family and body type;
- the wardrobe kind (clothing, hair, prop, anatomy) and the fit kind (conforming, footwear, rigid attachment, strand), recorded by
  the converter (rule 9);
- the file's own cloth settings, kept apart from the user's overrides of them (`ClothState::native`,
  `figure_wardrobe.cpp:1375-1376`; overrides in `clothSettings`, `:1157-1206`);
- the simulation kind (dynamic, addon, static collider, none), freeze, visible and collides in simulation, and whether the settings
  were authored or defaulted;
- the conforming collider's smoothing (smoothing and collision iterations, tight);
- the rest clearance or layer, which also replaces the collider's per-pass recompute (finding 13);
- the foot pose for heels, as a rotation in the spec joint's rest frame, applied through the target's `orient` (not copied axis by
  axis: G8F's and G9's feet differ by about 8° about z);
- the biped slots a Skyrim file names.

**Per cage vertex,** in the item's own vertex order (its morphs, dials and dForce maps index it, `figure_wardrobe.cpp:102-105`,
`:1157-1206`):
- **Inside the clearance band:** an address found by projection along the source body's interpolated normals, searched only in the
  region of the vertex's strongest authored bone, as `BindFilter` limits leggings today (`bind.hpp:24-31`). Its offset is in a
  smooth frame: the interpolated normal, with a tangent from the region's spec limb axis.
- **Beyond the band** (a hem between the legs, a cape, coat tails): no surface address. The vertex is carried by the map's space
  deformation, the clone's displacement field or the fit's graph. That is sampled with geodesic weights limited to its region and
  its parent region, so a hem between the thighs takes thigh and pelvis, never the other thigh alone. The two blend across the
  band's last centimetre.
- **Weights** on spec joints, up to 8 influences, plus the dual-quaternion share (one value or a per-vertex map, from
  `skin_settings`), or a mark that they are to be transferred. TriAx sources are reduced as `rig.cpp:202-223` does.
- **The cloth arrays,** one full-length array per setting (`cloth::Surface`).

**Topology:**
- polygons with quads kept (shear rows come only from quads);
- strand lines (start and vertex lists) with the per-strand cloth settings (`dforce.hpp:57-68`);
- rigidity groups by cage vertex;
- for Skyrim, the drawn-vertex→cage map with its UV seam overrides and normal groups;
- the authored rest cage, kept for re-conversion and the cache key only. The cloth's rest lengths come from the decoded cage, as
  they come from the fitted cage today (decision 6).

The drawn mesh, materials and textures are not stored: decode takes them from the source load at each wear.

**Attachments:**
- A rigid prop hung from a joint keeps its joint (by spec id) and its local transform (finding 5).
- A graft across topologies hides the target polygons whose centres fall inside its hidden region (through the maps), grown by one
  ring. Its seam is bound to the target surface by `SurfaceBinding`, not welded; exact seam welding stays within one topology.
- Strands: roots are addressed, and each strand rides its root.

**Cache key:** the source file's content, the source type's map key, and the SHA of `figure/garment/*`.

### Decode (`figure/garment/decode.*`)

1. Blend the three reference corners' images on the target.
2. Project the result onto the target within the address's region, by a local search from the nearest image. The triangle and
   barycentrics it lands on are the `SurfaceBinding` handed on; `bindToSurface` does not run on a decoded item.
3. Rotate the offset out of the reference's frame through the target map's per-vertex rotation.

Morph following then runs on that binding, as it does today.

### Consumers

| Consumer | Today | With the layer |
|---|---|---|
| Wear (`Figure::prepareWear`) | `fitItem`, then `bindToSurface` | `decode`, which hands its own `SurfaceBinding` on |
| Pose follow (`PoseRig::addFollowers`) | one leader, local turn | through the figure's chain (step 1); layer garments skin to figure bones (step 5) |
| Morph follow (`morph::Follower`) | projection through the binding | unchanged; own copies only within the generation (0r) |
| Soft flesh (`WornItem::follows`) | the binding | unchanged |
| Cloth (`Cloth::prepare`) | `DforceData`, cage skin | the format's cloth section, quads kept |
| Collider and Tight hiding | per-pass `restClearance` | the format's clearance or layer |
| Heel pose (`commitWear`) | axis names through `matchBone` | spec rest frames |
| Retarget (`pose/retarget.cpp`) | `Limbs` from `parseBone` | the spec's chains and rest directions |
| Generation readers | path regexes (`classifyDaz`, `src/fv_host_figure.cpp:626`, `:682`; props topic, `src/fv_host_props.cpp:392`; app folder readers) | `identify.cpp`'s rule |
| Fit warning | matched/total bones, skipped for `ownRig` (`figure_wardrobe.cpp:825`) | the converter's recorded rig |
| glTF export | the item's own skin, four influences | the figure-bone skin from step 5, four influences |
| Scene file (`src/lib/scene/sceneFile.ts:42`) | worn `rel` | `rel` plus the Fit choice |
| Ragdoll, VaM, contact, flesh, procedural layers, shape sliders | `parseBone` slots | spec ids |
| Pose tab groups, mirror | regexes | spec regions and sides |

### Protocol and UI homes

The layer is mostly invisible: an item fits better. Three things show:
- **The fit note** in the Wardrobe tab says which path fitted the item: "fitted through the common layer", or "fitted the old way:
  <why>". Today's note is at `fit.cpp:226-233`.
- **A per-item Fit chooser, Common or Old,** in the worn item's section (`src/components/WornFit.svelte`), saved in the scene file.
  - It is there for the user to compare by eye while the layer is new.
  - A missing value reads as Old until step 6 flips the default.
  - Next free protocol, plumbed as `wardrobe.tight` is: `{prop, item, ...}`, journaled, saved with the item.
- **Progress.** A Skyrim map being made shows as a job ("Mapping CBBE onto Genesis 9"), like a texture cook. It is made once per
  body type and cached: 4.0 to 4.8 s in 3b, with the loads. A clone map is quick enough to need none (0.4 to 0.5 s in 3a).

## Steps

Each step ships alone, with a commit and renderer pin, unit tests, and something to look at. Each heading gives the step's
difficulty, by what can go wrong rather than by time:
- **Easy:** follows a pattern the code already has.
- **Moderate:** new code with a clear shape.
- **Hard:** new numerics, or it changes a path every pose or every wear goes through.
- **Hardest:** parity with something chaotic, or a change that every format and figure depends on at once.

Steps 0 to 3b are built. What they built, measured and left out is in the record at the end of this file.

### 4. Garments as addresses. Hard. Next free protocol (the Fit chooser). Depends on 3.

*4a, first part, built 2026-11-10 (renderer 7639073, 603d71f; protocol 56), awaiting a look. Not in the app until
`pnpm renderer:build`.*
- *What's there* (`figure/garment/`):
  - *`convert`: each cage vertex is bound to the closest outer skin of the body the garment was made on, within its limb. Its
    height off that skin is taken along the skin's smooth normal, and the rest of its offset goes over by the map's frame
    turn. The place is carried through the type's clone map onto the reference. An address holds its vertex fully within
    2 cm of the skin, fading to nothing at 5 cm.*
  - *`decode`: on Genesis 9 (the figure's base cage), the address's place and the same height along the smooth normal there.*
  - *`settle`: the cage starts as the bone transfer leaves it. A held vertex goes to its decoded place. Cloth nothing holds
    takes the change of the held cloth nearest it along the mesh, evened over 24 rounds, so a skirt moves with its waist.
    Held cloth that bridges a crease (each side told to follow its own skin) is let go: from an edge pulled to 1.3 times
    its length, wholly at 2.*
  - *`maps`: a type's map kept in memory, made again when the library's bases are read again.*
  - *The push out of the body runs after, as before.*
- *Where it applies (first part):* clothing, not footwear or strand hair, from Genesis 8, 8.1, 3 or 2, on a Genesis 9 figure
  whose library has the clone morph. Anything else takes the old fit, and the item's note says why. The second part
  widens it.*
- *The chooser:* Wardrobe, the worn item's Fit section, a "Common fit" switch marked Experimental, off by default. It shows
  for items the layer can fit. `wardrobe.fit` puts the item on again under its id with its settings, dials, colour and edits;
  it is a step of the history, and the scene file keeps it (`fit: "common"`).*
- *Measured with fv_parity's `clearance` step (`"fit": "common"`), which now reports the fit's stretch along the cloth too.
  Change in clearance inside the band is the median with its 5th and 95th percentiles, in cm. "Pulled" counts cage edges
  over 3 mm fitted to more than 1.5 times their length, and to under half:*

  | Garment (on Polina 9) | Old: change | Old: pulled | Common: change | Common: pulled |
  |---|---|---|---|---|
  | M7UP Top (G8) | -0.05 [-0.23, 0.07] | 466 / 124 | -0.00 [-0.01, 0.00] | 2 / 0 |
  | DG Top (G8) | -0.07 [-0.34, 0.22] | 0 / 24 | -0.00 [-0.01, 0.00] | 0 / 0 |
  | Commando Tactical Vest (G8) | -0.10 [-0.56, 0.15] | 285 / 8 | -0.00 [-0.02, 0.00] | 40 / 2 |
  | Basic Wear Tank Top (G8) | -0.04 [-0.16, 0.05] | 508 / 18 | -0.00 [-0.01, 0.02] | 6 / 0 |
  | Street Girl Top (G8) | -0.05 [-0.36, 0.08] | 147 / 33 | -0.00 [-0.02, 0.00] | 24 / 1 |
  | GG Top (G8) | -0.07 [-0.23, 0.16] | 0 / 0 | -0.00 [-0.01, 0.00] | 0 / 0 |
  | Creekside Shirt (G8) | -0.10 [-0.70, 0.09] | 76 / 43 | -0.00 [-0.04, 0.00] | 13 / 16 |
  | SU Sports Top (G8) | -0.05 [-0.21, 0.08] | 23 / 0 | -0.00 [-0.01, 0.00] | 0 / 0 |
  | Kya Top (G8) | -0.13 [-0.53, 0.05] | 370 / 78 | -0.00 [-0.04, 0.00] | 0 / 0 |
  | Basic Wear Top (G3) | -0.02 [-0.22, 0.26] | 61 / 2 | -0.00 [-0.01, 0.11] | 0 / 0 |
  | School Girl Shirt (G3) | -0.11 [-0.89, 0.07] | 440 / 201 | -0.00 [-0.03, 0.01] | 753 / 115 |
  | Summer Star Top (G3) | -0.04 [-0.33, 0.16] | 182 / 0 | -0.00 [-0.01, 0.02] | 0 / 0 |
  | Dark Storm Corset (G3) | -0.03 [-0.13, 0.03] | 0 / 9 | -0.00 [-0.01, 0.00] | 0 / 0 |
  | Dark Storm Pants (G3) | -0.03 [-0.13, 0.06] | 255 / 266 | -0.00 [-0.01, 0.02] | 7 / 41 |

  *On the plain Genesis 9: Kaylee Dress -0.06 [-0.55, 0.28] and 1221 / 161 to -0.00 [-0.03, 0.00] and 193 / 31; Ruched
  Occasion Dress II -0.04 [-0.31, 0.16] and 50 / 24 to -0.00 [-0.01, 0.00] and 0 / 72; Creekside as on Polina.*
- *Against the gate: no region's clearance is worse than Old on any of the 17, and the chest and collar tails (up to 1.1 cm
  tighter) are gone. A fit costs 1 to 25 ms more an item (33 to 41 ms a top, 124 to 149 the largest); a type's map costs
  0.4 to 0.5 s the first time it is used in a session.*
- *Found:*
  - *School Girl Shirt is pulled more than by the old fit, over the top of the shoulder. Genesis 3 rests in a T-pose, and the
    reference is turned into it by linear skin with no correctives (3a: armpit 1.0 cm p95), which bunches its skin there;
    cloth addressed on bunched skin is stretched when it is decoded on Genesis 9's. The fix is in the map: the reference
    posed with its correctives.*
  - *Kaylee Dress's cloth between the legs is pulled 6 to 8 times its length by both fits. The bone transfer blends the left
    and right thigh's moves at the middle. Rule 6's one side's limb plus the common parent (step 5) is the fix.*
  - *Ruched Occasion Dress II has more edges under half their length (72 against 24), between the thighs, which lie closer
    together on Genesis 9.*
- *Differs from the design above:*
  - *the offset is from the closest point, not a projection along the normals. It is exact on the garment's own body, and
    what lies across the skin goes over by the frame turn;*
  - *cloth beyond the band is carried by the cloth round it over the bone transfer, not by the map's space deformation;*
  - *the band is 2 to 5 cm, as the old shape correction's 1.5 to 5, not 3;*
  - *`bindToSurface` still runs on the fitted cage: decode's own binding isn't handed on yet;*
  - *a converted garment isn't kept on disk: it is converted at each wear;*
  - *a file's items are fitted one way when a scene opens: the common layer's when any of them was saved so.*
- *Left in 4a:*
  - *a target other than Genesis 9 (a Genesis 9 dress on Genesis 8), through the target's map;*
  - *decode's binding handed on, with the crease test;*
  - *the garment on disk, with the item's facts;*
  - *Skyrim outfits addressed where the direct fit lands them;*
  - *of the tests listed below: the sleeve's offset (the gate measures it on real garments instead), the bust beyond 6 cm,
    the long skirt's hem, and the crease side.*
- *Tests `Garment.*`: converted and decoded onto its own body unchanged; a shell keeps its height on a thicker body; an
  offset turns with the body's frame; an address holds less with distance, and holds under the skin; cloth nothing holds
  moves with the cloth that is, and cloth joined to nothing held stays; a vertex held in part goes part of the way; cloth
  bridging a crease shares the pull; an address moves a vertex no further than the cap.*
- *Look at, after `pnpm renderer:build` (app closed): a Genesis 9 figure in a Genesis 8 top or dress. Wardrobe, select the
  item, Fit, Common fit on and off: the chest, collar and under the arms should sit as the garment was made, where the old
  fit pulls it up to a centimetre tighter. Then undo, and a scene saved with it on, opened again.*

*4a, second part, and 4b, built 2026-11-10 (renderer b04879e, 395477f), awaiting a look with the first part.*
- *Any two mapped types (b04879e).* `decode` takes a target of another topology than the reference's: the address's place on
  the reference as it lies on the figure's type (its map's laid reference), put on the figure's own skin by the closest
  point, with the offset across turned back out of the reference base's frame. Genesis 9's own map is every vertex at
  itself (`garment::referenceMap`). So a Genesis 9 garment goes on a Genesis 8, 8.1, 3 or 2 figure, and one of those on
  another.*
- *The binding handed on (b04879e).* A vertex its address holds whole, and that the settle and the push left where the
  address put it (within 0.05 cm), keeps that place as its binding to the body (`FitDetail::placed`,
  `garment::withPlaces`): the other vertices bind by the closest point as before. Cloth in a crease follows the side
  its address is on. Unit-tested on a synthetic crease; not measured on a figure, as it changes what follows a morph,
  not the rest fit.*
- *Boot shafts (4b, 395477f).* A boot takes the common fit as it took the old shape correction: all of it on the shaft,
  fading to none on the foot, which keeps the bone transfer and its box. A shoe is left alone.*
- *Measured, as above. Genesis 9 garments on Genesis 8 Basic Female:*

  | Garment (on Genesis 8 Female) | Old: change | Old: pulled | Common: change | Common: pulled |
  |---|---|---|---|---|
  | G9 Base Shirt | -0.01 [-0.20, 0.26] | 91 / 0 | -0.00 [-0.02, 0.00] | 80 / 0 |
  | G9 Base Shorts | -0.01 [-0.13, 0.19] | 67 / 6 | -0.00 [-0.01, 0.18] | 50 / 0 |
  | Creekside Shirt G9 | 0.01 [-0.19, 0.38] | 83 / 1 | -0.00 [-0.03, 0.00] | 74 / 0 |
  | Creekside Shorts G9 | -0.01 [-0.19, 0.22] | 4 / 0 | -0.00 [-0.01, 0.00] | 24 / 0 |
  | Heavenly Council Suit | 0.02 [-0.07, 0.17] | 22 / 20 | -0.00 [-0.01, 0.00] | 34 / 0 |
  | Scarlett Lingerie | 0.03 [-0.08, 0.17] | 6 / 4 | 0.00 [-0.00, 0.13] | 12 / 0 |
  | TSO Bullet Vest | 0.28 [-0.36, 0.68] | 176 / 0 | -0.00 [-0.03, 0.01] | 104 / 25 |
  | Kaylee Dress (G9) | -0.03 [-0.42, 0.10] | 370 / 738 | -0.00 [-0.03, 0.00] | 248 / 11 |

  *The clearance holds on all eight. Edges pulled past 1.5 times are fewer on five and more on three (Creekside Shorts,
  Heavenly Council Suit, Scarlett Lingerie), where the old fit had more edges under half instead. On Genesis 3 Female: G9
  Base Shirt -0.01 [-0.21, 0.31] and 302 / 0 to -0.00 [-0.06, 0.09] and 409 / 9, the T-posed shoulder again; two Genesis 8
  tops come out as the old fit has them, which between Genesis 3 and 8 is already vertex for vertex. The 14 on Polina 9
  are unchanged from the first part.*
- *Six Genesis 8 boots on Genesis 9 (Creekside, Commando, Thigh High Ballet, Moyu Vogue Tall, Canvas Lace Up, Andromeda):
  the shin's change in clearance goes from -0.03 to -0.06 cm median, with 5th percentiles down to -0.35, to -0.00 to -0.01
  with 5th percentiles down to -0.24; the thigh of the thigh-high pair from [-0.10, 0.00] to [-0.01, 0.00]; the foot as
  before. Pulled edges are the same or fewer (Thigh High Ballet 536 / 116 to 174 / 22).*
- *Not built, and why:*
  - *the garment on disk. A conversion costs 1 to 25 ms an item with the bind cache under it, so a copy on disk would save
    less than reading it. It comes back when step 5 gives conversion more to do;*
  - *Skyrim outfits addressed where the direct fit lands them. Until step 5 that address is the binding they already
    get;*
  - *4c, strand roots. The old fitter's strands were fixed in 0s, and no strand hair made for an older Genesis was at
    hand to measure a change on;*
  - *4d and 4e, grafts across topologies and rigid props by spec joint: 0h's notice and 0i's carry stand.*
- *Tests added: a shell onto a body of another topology, bound to that body's own vertices; an offset turned back into
  the target's frame; a vertex in a crease bound on its address's side, and `withPlaces`; the reference's own map.*
- *Look at, with the first part's: a Genesis 9 top on a Genesis 8 figure, Common fit on and off; a Genesis 8 boot on
  Genesis 9, the shaft at the calf and knee; and a body dial moved with a fitted top on, the cloth under the arm and under
  the bust following its own side.*

**4a. Conforming garments, and the Fit chooser.** *Hard.* Lays down `figure/garment/` as above:
- `convert`, the format, `decode`, the cache;
- the fit note and the per-item chooser, default Old;
- conversion at first wear (decision 4);
- **a garment with no body to map through** (a Skyrim outfit over skin it doesn't carry) is put on by the direct fit, and
  addressed on the target where it lands. It then takes the target's weights (step 5) and follows its morphs like any other
  garment. Where the carried body does cover (matched to a whole body at hand), those vertices go through the map.

*Tests:*
- a garment converted and decoded onto its own body is unchanged;
- a sleeve converted on G8F and decoded on G9 keeps its offset from the arm within 1 mm;
- a bust beyond 6 cm (CBBE onto G9) follows fully;
- a long skirt decoded onto G9 keeps every hem edge within 1.2× its source length;
- the `SurfaceBinding` decode hands on puts every crease vertex (armpit, crotch, gluteal fold, under-bust) on the side its
  address names;
- a garment that took the direct fit is addressed where it landed, and decodes back onto that body unchanged.

*Gate:* the measuring script with decode: no region worse than Old, and armpit, bust, crotch and knee better.

**4b. Footwear shafts. Moderate.** The foot keeps the rigid box (a heel's rest is posed); the shaft is decoded, blended by foot
weight.

**4c. Strand roots. Moderate.** Roots decoded, each strand carried with its root.

*Built 2026-11-10, awaiting a look; with Common fit on. Not in the app until `pnpm renderer:build`.*
- *What was off, measured first* (fv_parity's `clearance` step now prints a strand hair's roots: their clearance from the
  skin as made and the change worn): three Genesis 8 strand hairs (outoftouch's Curly Mid Part, Side Swept Glam and Soft
  Curl Casual Long) on the plain Genesis 9. The old fit keeps the strands themselves well (the head's change 0.02 to
  0.04 cm median), but their roots, on Genesis 8's scalp as made (0.00 [-0.05, 0.05]), stood 0.15 cm [0.10, 0.20] off
  Genesis 9's: the shape correction leaves them under the scalp and the push puts them out at its 1.5 mm.*
- *What it does* (`garment::carryRoots`, after the push in `fitItem`): each root's address on the reference (convert) is
  decoded onto the figure, and the root put there at the height it had over its own body (bound to the source base); its
  strand follows, all of the move at the root and none 2 cm along it, so the rest keeps the fit it had.*
- *Measured* (roots: change, cm, median [5%, 95%]; and those over 2 mm off):

  | Hair | Old fit | Common fit |
  |---|---|---|
  | Curly Mid Part Style Hair G8 | 0.15 [0.10, 0.20]; 758 of 15,223 | -0.00 [-0.08, 0.09]; 9 |
  | Side Swept Glam Style Hair G8 | 0.15 [0.11, 0.19]; 159 of 13,358 | -0.00 [-0.07, 0.06]; 0 |
  | Soft Curl Casual Long Hair G8 | 0.14 [0.10, 0.19]; 312 of 14,512 | -0.00 [-0.08, 0.06]; 2 |

  *The strands' change on the head is as before ([-0.21, 0.38] at most). It costs 13 to 43 ms a wear.*
- *Not done:* the root's turn (a strand keeps the direction the fit gave it, which on the head is the old fit's);
  strand hair from Genesis 3, and men's.*
- *Test:* `GarmentStrands.ARootGoesOntoTheSkinAtItsHeightAndItsStrandFollows`.*
- *Look at:* one of the three on Genesis 9, Common fit on and off, close on the parting and the hairline: the roots on
  the scalp, not a thin gap under them.*

**4d. Grafts across topologies. Moderate.** As in "Attachments" above. This replaces 0h's notice.
- *Test:* a G8 graft on G9 hides the polygons under it, not by number.

*Built 2026-11-10, awaiting a look; with Common fit on. Not in the app until `pnpm renderer:build`.*
- *What it does* (`garment::hiddenThrough`, called from `fitItem`; `FitDetail::hides`): a graft fitted by the layer onto
  another mesh hides the figure's polygons under its hidden region, carried through the two bodies' maps. Each source
  vertex takes its signed distance from the region's edge (the base cage now keeps each triangle's polygon); the
  reference takes that where it lands on the source, the figure where it lands on the reference; a polygon is hidden when
  its corners' mean is inside. A first try by the share of a vertex's polygons hidden missed the region's corners (the
  test caught it): a share doesn't blend as a distance does.*
- *Not grown by a ring,* as "Attachments" said: the seam lies on the region's edge, so a ring more would open a hole
  beside it. Measured, the seam's nearest skin is on the edge for 29 of its 34 vertices, drawn skin for 4, hidden for 1.*
- *The seam on the skin:* a graft's seam is welded to its own figure's skin, so it is put on the figure's skin at its
  decoded place, not at the height its address carries (the reference laid on Genesis 8 lies 1.6 mm off it there); and a
  graft the layer fitted isn't pushed out of the body, which lifted the seam 1.5 mm and its inside out of the body.*
- *Its own figure's mesh by its counts* (`graftGender`): a graft names the vertex count of the mesh it was made for, so
  the base whose count it is chosen over the path's gender ("Genesis 8 Male Genitalia For G8F" is the woman's).*
- *Measured* (fv_parity's new `graft` step; Genesis 8 Female Genitalia on the plain Genesis 9):

  | | Old fit | Common fit | On Genesis 8 Female |
  |---|---|---|---|
  | Skin hidden | none, with a notice | 190 polygons, 97 cm² | 82 polygons, 116 cm² |
  | Seam from the hidden edge, cm (median, p95) | | 0.20, 0.91 | 0, 0 |
  | Seam off the skin, cm (median [5%, 95%]) | 0.22 [0.14, 0.40] | 0.00 [-0.20, 0.01] | 0 |
  | Clearance change against its own body, cm | | 0.00 [-0.07, 0.02] (0.37 [0.04, 0.88] with the push) | |

  *The area is a sixth less: Genesis 9 is smaller there, or the edge falls inside; the seam's sides above say it's
  not a ring of either. The first wear is about 0.45 s slower (the maps read), later ones 46 ms.*
- *Not done:* the seam's subdivision (graft and skin are refined apart, unwelded, as before on another mesh); a graft's
  own morphs and correctives (it takes the body's projected, as any refitted item); Genesis 3 grafts and male figures
  not measured.*
- *Tests:* `Garment.AGraftOnAnotherTopologyHidesThePolygonsUnderItNotByNumber`, `Garment.AGraftWithNothingToReadHidesNothing`.*
- *Look at:* Genesis 8 Female Genitalia on Genesis 9 with Common fit on: no skin through it, no hole round it, the seam
  flush with the skin; with Common fit off, the old notice.*

**4e. Rigid props by spec joint. Moderate.** This replaces 0i's base-skeleton carry.

*Built 2026-11-10 as "a rigid part moves with what it sits on", awaiting a look. Not in the app until `pnpm renderer:build`.*
- *What was wrong, measured first* (fv_parity's new `prop` step: a part's clearance from the skin, vertex by vertex, on
  its own base as made and on the figure worn): 0i moves a prop by its joint, so LadyJewel's tiara came onto Genesis 9
  9.24 cm lower with the head joint but sat 1.20 cm [1.11, 1.39] further off the head than on Genesis 8. Worse, a part
  with no skin inside a fitted item didn't move at all: Smaroula Beret's treble-clef pin hangs from the beret's own head
  bone, which stays where it was made at rest, so it stood where Genesis 8's head was, 2.2 cm off its beret and 6.7 cm
  further off the skin, while the beret was fitted down onto Genesis 9.*
- *What it does* (`figure/garment/rigid.*`, `placeRigidParts` in `fitItem`): each part with no skin is moved by the best
  turn and shift (Horn's; a shift alone under four points or past 20°) of the surface it sits on, first that applies:
  its item's own mesh where it lies within 1 cm of it, as made to as fitted (both fits: the pin was a bug either way);
  with the Common fit, the source body's skin within 5 cm, to where the maps put it on the figure; else the item bone
  it hangs from, by the bone transfer. The move goes into the part's mesh, against what the commit does at rest (a
  figure bone's prop moves by its joint; a part under an item bone stays). A prop now offers the Fit switch where the
  maps are installed. Not by spec joint, as the plan had it: the joint was what put the tiara off.*
- *Measured on the plain Genesis 9 (clearance change against its own base, cm, median [5%, 95%]):*

  | Part | Before | Old fit now | Common fit |
  |---|---|---|---|
  | LadyJewel tiara | 1.20 [1.11, 1.39] | as before | 0.22 [0.18, 0.29] |
  | Smaroula Beret's pin (from its beret: 0.02 as made) | 6.67 [5.79, 7.56], 2.22 off the beret | 0.75 [0.29, 1.21], 0.04 off | 0.07 [-0.01, 0.11], 0.11 off |
  | QoS butt plug (inside the body) | 0.25 [-0.14, 1.27] | as before | -0.34 [-0.68, -0.21] |

  *The plug is a draw: a narrower spread, a few millimetres deeper. A part inside the body has only the skin round its
  base to go by.*
- *Not done:* a prop held in the hand (none of Genesis 8's in the library: the grip would want the hand's patch, which
  bends); a part on another rigid part (a gem on the tiara moves with the tiara only if both are one mesh); Genesis 3
  and men's props not measured.*
- *Tests:* `GarmentRigid.TheBestMoveIsTheTurnAndShiftThatMadeIt`, `GarmentRigid.FewPointsOrATurnTooFarMoveByTheShiftAlone`,
  `GarmentRigid.ThePartsSurfaceIsWhatLiesWithinReach`.*
- *Look at:* LadyJewel's tiara on Genesis 9, Common fit on and off (sitting on the hair as on Genesis 8, not lifted);
  Smaroula Beret on Genesis 9 either way: the treble clef on the beret, not floating above it.*

**Look at:** a G8F dress and Helga on Genesis 9, Common against Old: shoulders, armpits, bust and the knee. This is where the old
path goes wrong.

### 5. Weights on our skeleton. Hard. No wire change. Depends on 2a and 4a.

*First part built 2026-11-10 (renderer b067d10), awaiting a look. Not in the app until `pnpm renderer:build`.*
- *What's there* (`figure/garment/weights.*`): a mesh the common fit covers is skinned to the figure's bones as well as its
  own. Each cage vertex takes the body's influences, and its dual quaternion share, at the place its binding names (4a's
  handed-on place where there is one, the closest point elsewhere), by how near the skin it lies: all of them within 2 cm,
  none beyond 5. For the rest it keeps the weights it was made with, on its own bones, which still follow the figure's
  (step 1). The new skin is made at the end of `prepareWear`; the commit appends the body's bones, as they are bound
  then, to the mesh.*
- *Skyrim outfits take it too,* where the direct fit lands them, so the Fit switch is offered for them: on, the fit is the
  same and the cloth on the skin bends as the skin does. Their own rig has three spine joints to Genesis 9's four, and no
  counterpart for its neck and twist joints.*
- *Not footwear (a foot's rigid sole would bend with the toes), nor strand hair.*
- *Measured with fv_parity's `clearance` step, which now takes `"poses"`: under each pose, the cages as they are drawn
  (morphs and skin, no collision pass), the change in clearance from the rest pose for the vertices within 3 cm of the
  skin there (median with 5th and 95th percentiles, cm), and how many lie over 3 mm under the skin. On the plain Genesis
  9, under 3D Sugar's Long Strides, Running and Hand On The Head:*

  | Garment | Old: change, worst pose | Old: under the skin | Common: change, worst pose | Common: under the skin |
  |---|---|---|---|---|
  | Kya Top (G8) | -0.01 [-0.56, 0.30] | 284, 298, 234 | -0.01 [-0.08, 0.01] | 0, 0, 0 |
  | Ruched Occasion Dress II (G8) | 0.00 [-0.42, 0.31] | 122, 86, 172 | -0.00 [-0.03, 0.01] | 44, 43, 85 |
  | Dark Storm Pants (G3) | 0.00 [-0.19, 0.21] | 27, 155, 67 | -0.00 [-0.03, 0.00] | 17, 92, 26 |
  | Basic Wear Tank Top (G8) | 0.01 [-0.15, 0.10] | 0, 78, 1 | -0.00 [-0.02, 0.01] | 2, 85, 0 |
  | Creekside Shirt (G8) | -0.00 [-0.73, 0.16] | 164, 116, 105 | -0.00 [-0.59, 0.00] | 127, 95, 70 |
  | Helga's dress (Skyrim) | -0.05 [-2.61, 0.52] | 434, 956, 933 | -0.00 [-1.89, 0.01] | 70, 425, 73 |
  | Helga's choker (Skyrim) | 0.14 [-1.85, 0.78] | 79, 156, 138 | -0.00 [-0.02, 0.00] | 0, 0, 0 |

  *The old path's counts include what it left under the skin at rest (Kya Top 213, Creekside 33, Ruched 35); the common
  fit leaves none.*
- *What is left under the skin is where the body folds on itself: the hip crease in a run (the tank top's hem, the pants,
  Helga's dress), the armpit. Cloth there follows its own skin exactly, and the skin on the other side of the fold passes
  through it; with no collision pass in the measure, that counts as under. The app's collider meets it. The loose
  Creekside Shirt gains least: most of its cloth hangs off the body and keeps its own weights.*
- *Costs 2 to 4 ms a wear.*
- *Not built of rule 6:*
  - *a chain's weights transferred where the figure has a joint the garment's rig doesn't. Cloth off the skin still poses
    by its own bones through step 1's followers;*
  - *a loose vertex kept to one side's limb and the common parent (Kaylee Dress's cloth between the legs);*
  - *the followers themselves stay: a garment's own bones carry its loose cloth;*
  - *footwear, and a boot's shaft by the foot's weight.*
- *The plan's gate (the largest gap from step 1's path within 3 mm, except where the old path was wrong) is not what was
  measured: the old path is wrong in most of the band, so the measure is against the posed skin instead.*
- *Tests `GarmentWeights.*`: cloth on the skin takes the skin's weights there, the body's bones after the garment's own;
  cloth held in part takes a share of each; a corner with no weights is left out; the dual quaternion share goes over;
  hold falls with the distance off the body.*
- *Look at: a Genesis 9 figure in a Genesis 8 top, and in Helga's dress, Common fit on and off, under a deep kneel, a
  stride and arms overhead: the cloth at the shoulders, elbows, hips and knees should bend with the skin under it, and
  skin shouldn't break through where the old path let it.*

*Second part built 2026-11-10 (renderer 7119941, ba5338d), awaiting a look with the first.*
- *The bones' tears mended (7119941, `garment::mend`).* Kaylee Dress's cloth between the legs was the case: its centre
  seam has each side wholly on its own thigh (0.98 of its weight), so where the figure stands narrower the bone transfer
  carries the two sides across each other, and where it stands wider, apart. Before the addresses are settled, the
  vertices round an edge the transfer left over twice its made length (or under half) take the middle of how far their
  neighbours moved, and those that leaves torn after them. Kaylee Dress's worst edge: 8.6 times its length to 2.2 on
  Genesis 9, and 11.5 to 2.6 on Genesis 8. The other garments measured are as they were or a little better. An edge
  turned round by less than that isn't found: the test is by length, which a limb's turn between rest poses doesn't
  change.*
- *A boot's shaft takes the body's weights (ba5338d),* its foot keeps its own, by each vertex's share on the foot's bones;
  a Skyrim boot too. Under the stride and the run: Thigh High Ballet Boots' band from [-0.14, +0.35] cm to [-0.03, +0.01],
  Helga's boots from [-0.17, +0.08] to [-0.04, +0.02]. A shoe is left alone.*
- *Still not built of rule 6:* a chain's weights transferred for cloth off the skin where the figure has a joint the
  garment's rig doesn't (step 1's followers pose it), and the followers taken away.*

*Third part, the chain transfer, built 2026-11-10, awaiting a look with the rest. Not in the app until `pnpm renderer:build`.*
- *What it does* (`garment::transferChains`, before the body's weights in `prepareWear`, with the Common fit): step 1's
  following moves each of a garment's bones as its leader moves, so nothing is lost, but cloth on the bone below a joint
  no garment bone follows didn't bend there. A Skyrim outfit's Spine2 follows Genesis 9's spine3 and its Neck neck1, so
  spine4 and neck2 have none. That bone's cloth past the joint's centre, along the chain from its leader to its
  child's, is now weighted to the joint, over 1.5 cm either side.*
- *Measured* (fv_parity's `clearance` step prints the cloth over 5 cm off the skin weighted to the figure's spine and neck
  joints, which the body's weights never reach): the game's arch-mage robe, farmer's robe and wedding dress on Genesis 9
  take 429 of 1,900, 114 of 630 and 338 of 1,330 vertices over; nearly all lie on the skin, where the body's weights
  take over anyway. Off the skin it is the arch-mage robe's 9 and the wedding dress's 18 (on spine4), none with the old
  fit. A cape or a hood would have more; none is at hand.*
- *Not built:* the followers taken away (they still carry the loose cloth on the garment's own bones); a loose vertex
  kept to one side's limb (the tears are mended, 7119941).*
- *Test:* `GarmentWeights.ClothPastAJointNoItemBoneFollowsTakesThatJoint`.*

Lays down rule 6. Layer garments skin straight to the figure's bones, with the target's dual-quaternion share inside the band.
They no longer use followers: `rebind()` already covers centre moves (`pose_rig.cpp:786-793`). Step 1's world-delta following
stays for the Old path and same-generation items.

**Tests:**
- a sleeve with transferred weights bends with the forearm within 1 mm at the cuff;
- at a ±60° stride, a split and a deep kneel, every hem vertex's blended 3×3 has a determinant of at least 0.25, and no vertex
  carries weight on both thighs;
- a Skyrim bodice's chain transfer leaves spine4 and neck2 weighted.

*Gate:* on the 13 garments plus Helga under the walk clip, the largest vertex gap from step 1's path is within *est.* 3 mm, except
where the old path was wrong.

**Look at:** a G2 or Skyrim outfit under a deep kneel and arms overhead.

### 6. The layer by default. Easy. No wire change. Depends on 4a-4e and 5.

A missing Fit value now reads as Common where the layer can fit the item. Its own commit, gated on the measuring script: no region
worse than Old on the 13 garments plus Helga. Rule 8's fallback stays for items the layer can't convert, and for users without
Genesis 9's base.

**Look at:** saved scenes with cross-generation items, opened before and after.

### 7. Converters. Moderate each. Depends on 6.

*Hard pieces built 2026-11-10 (renderer a03cb95), awaiting a look. With the common fit only, so the old fit stays the
old fit to compare against.*
- *Found by what they are (`garment::hardPieces`), in any garment, DAZ's or Skyrim's: a part of the cage joined to
  nothing else that is no longer than 8 cm corner to corner (and isn't the garment's own body), or up to 45 cm with every
  vertex on the same weights (a plate on one bone; a skirt hung all on the hip is longer).*
- *Through the fit (`keepPieces`): each is put back in the shape it was made in, turned and moved as a whole to where the
  fit and the push left it, and sized as a whole by what the fit sized it, within 0.8 to 1.25.*
- *In a pose (`rigidSkin`): those no longer than 4 cm, and those on one set of weights, share one set of weights, so a
  pose carries them whole. A part of 4 to 8 cm keeps its own weights: it may as well be a strip of lace. Making all of
  them rigid put Helga's dress further under the posed skin (70, 425, 73 vertices to 103, 499, 129): it has 117 such
  parts, 46% of its vertices.*
- *Measured, how far the fit bent the pieces' vertices from their made shape, old fit to common: Helga's dress 1.42 cm at
  most (0.42 p95) to none; her choker's 7 pieces 0.14 to none; Commando Tactical Vest's 76 pieces 0.43 to none; TSO
  Bullet Vest's 23 pieces 0.59 to none; Dark Storm Corset's 86 pieces 0.14 to none. The clearance and the posed numbers
  are unchanged.*
- *Not found this way: a plate joined to the cloth under it, or weighted across two bones. Not kept whole: a shoe's parts
  (it is fitted whole already), cloth dForce drapes, and a piece under a body dial, which still moves it vertex by vertex
  (DAZ's rigidity groups cover that for its own garments).*
- *Tests `GarmentPieces.*`: a small part joined to nothing is a piece, a small garment's only part isn't; a part on one
  set of weights is, up to a plate's length; a piece keeps its shape where the fit put it; a hard piece's vertices share
  one set of weights.*
- *Look at: Helga's dress and a tactical vest on Genesis 9, Common fit on: buckles, studs and pouches keep their shape,
  and in a pose the small ones don't bend.*

*A Skyrim outfit as cloth built 2026-11-10 (renderer 1a6ea24), awaiting a look. It is what the item's Cloth switch makes of
a file with no simulation settings; nothing changes for an item left conforming.*
- *Quads (`garment::pairQuads`, `figure/garment/quads.*`):* two triangles are a quad again when they share an edge, their
  normals are within 30 degrees and every corner of the quad is within 25 degrees of a right angle; the best pairs first.
  For the cloth's polygons only: what is drawn keeps its triangles. It runs for any mesh whose file has no settings, a
  triangulated DAZ item too. On Helga's fitted meshes: 78% of the dress's 34,840 triangles pair, 84% of the choker's, 78%
  of the boots'. Even triangles (a corner 30 degrees off) don't pair, by the threshold.
- *Pin map (`clothPins`, for `WornItem::pinBySkin`, a Skyrim outfit):* a vertex within 1 cm of the skin where it is bound
  is held, free from 2 cm (the live view's rule, `physics/cloth/proxy.hpp`), worked out when the switch goes on. The
  item's strength slider loosens what is eased, not what is held.
- *Trim is sewn on (renderer 56ec95d, `garment::stitchPieces`; it replaces the two points after this one, kept for the
  record).* A piece up to 8 cm within 3 cm of its mesh's own cloth is tied, each vertex, to the three corners of the
  nearest face of that cloth: a polygon of two in the cloth's settings, which the solver's model makes one stretch row
  (`ClothModel.aPolygonOfTwoIsAStitch`), and whose ends count as neighbours, so the trim doesn't collide with the cloth
  it lies on. It is as free as the cloth it is sewn to; over held cloth it is held, unsewn. A plate, and a piece with no
  cloth of its own mesh in reach, stays held to the bones. Helga's dress: 101 of 117 pieces sewn by 24,948 stitches, 16
  held; 5,475 vertices held, 2,733 eased, 10,678 cloth. *Not checked:* a light copy of the cloth (the copy is made of
  faces only, so stitches don't reach it), and the drape itself.
- *Hard pieces are held* (`garment::hardPieces`): a buckle or a strip of trim is joined to nothing, so as cloth it would
  fall from the cloth it sits on. Helga's dress: 13,791 of 18,886 vertices held, 1,239 eased, 3,856 cloth (without the
  pieces held, 10,992 would be cloth, most of them trim).
- *The flaw this leaves:* trim on cloth that drapes stays where the outfit's bones carry it, so it parts from the cloth by
  however far the drape moved. Riding the cloth under it (as a dForce add-on rides its surface) is the fix, not built.
- *Not measured:* the drape itself. No simulation was run; the numbers above are the settings' own.
- *Tests `GarmentQuads.*`:* a sheet cut both ways pairs back into its cells, wound as it was; even triangles, a fold and a
  quad stay as they are; a pin map by distance, a button held over free cloth, and settings that carry both.
- *Look at:* Helga's dress on Genesis 9 with Cloth on (Physics tab): the bodice stays on, the skirt falls and shears
  like cloth, and the trim on the skirt is where to look for the flaw above.

- **Skyrim:**
  - 0g2's skin space and weights: done in 0 (renderer 517aaff);
  - the body type detected (CBBE, 3BA's `L Breast01-03`, UNP/BHUNP, vanilla);
  - **a mod's packed archives.** *Built 2026-11-10 (app, `src-tauri/src/bsa.rs`): the installer unpacks the meshes and
    textures of the `.bsa` files in a mod's Data folder beside its loose files, which win, as in the game. The reader takes
    version 105 (LZ4 frames, unpacked by its own bounds-checked code) and 104 (zlib), checks every count and offset against
    the file and caps a file's size; a name can't lead out of the mod's folder. Checked on the installed game's own
    archives: of every tenth file, 1,884 meshes of `Skyrim - Meshes0.bsa` unpack as NIF files and 590 textures of
    `Skyrim - Textures0.bsa` as DDS. Version 104 stands on a made-up archive alone. No mod that ships one was installed.*
  - **the game's own outfits installed.** *Built 2026-11-10 (app; renderer 5b9927b for the survey). The game's folder, or its
    Data folder, installs as a mod named "Skyrim Special Edition" with only what a figure can wear and what that needs:
    meshes and textures under a folder named armor or clothes (the add-ons' too), the characters' bodies and skeletons, the
    characters' textures; not the first-person and ground copies, nor the faces baked per character. A dry run on the
    installed game: 7,974 files from 46 of its 93 archives. Pieces named alike are listed by their set ("iron f cuirass").
    Not installed here: that is the user's to do (2 to 3 GB).*
    - *The reader on those files* (`Nif.ARealFolderReads`, opt-in): all 3,497 armour, clothes and character meshes read;
      480 shapes are left out as BSDynamicTriShape (hair, beards, heads); of 1,118 pieces to wear 1,114 load (three are
      effect meshes, one is all skin). 682 carry skin to fit against; 432 (amulets, helmets, gloves, boots) carry none and
      are fitted by their bones alone.*
    - *Three on Genesis 9* (fv_parity, old fit to common, vertices over 3 mm under the skin in a long stride): iron
      cuirass 114 to 20, farm clothes 26 to 3, elven cuirass (no skin carried) 185 to 22. The cuirass's carried skin is
      671 vertices of arms and legs, so its clearance to the figure changes by -0.66 cm [-2.03, +0.97].*
  - **a Skyrim outfit through its whole body's map.** *Built 2026-11-10 (renderer 99ffcdc). Where the body a piece was made
    on is on the machine, the common fit maps the piece through that body's fitted map (3b), as it does a Genesis outfit
    through its clone map; before, a Skyrim outfit had no map and took the direct fit with the body's weights.*
    - *Which body* (`nif::wholeBody`): `femalebody` or `malebody` with its hands and feet, of the piece's own weight, under
      `meshes\actors\character\character assets` in the piece's own Data folder, then in the mods installed beside it.
      A piece that carries a body takes the one its own is cut from, and that is checked: nine in ten of its vertices
      matched by UV, and those a median within 1.2 cm of their matches. Measured against the game's `femalebody_1`: a
      vanilla piece lies on it exactly (0.00), the other weight's 0.79 cm off, a man's piece 2.07, Helga's UNP dress 1.87,
      and her CBBE dress matches only 66%. So a mod's outfit takes the game's body only when it was cut from it, and a
      CBBE or UNP outfit still needs its own body mod (decision 11: it then keeps the direct fit).*
    - *A piece that carries none* takes its own Data folder's body of its gender, where its place or name says which
      (`nif::genderOf`: a folder `f`, `m`, `female` or `male`; the name; a twin beside it, `torsof` and `torsom`; the
      man's being the one the game leaves unmarked, `goldamuletf` and `goldamulet`). A folder says for 630 of the game's
      1,971 pieces and the rest go by name; those that say nothing (rings, circlets, helmets both wear; not counted) and
      carry no body keep the direct fit. Another mod's body is never taken for a piece that carries none: nothing says
      it was made on it.*
    - *At its preset* (`bodymap::atPreset`): where the carried body lies off the file's, the whole body is read there, a
      matched vertex where the piece has it and the rest moved as those round them are. The map is by vertex, so it is
      the file's map read at that shape.*
    - *The map* (`garment::bodyMap`) is made once per body, 0.8 to 1.0 s for the game's (2,140 and 2,114 vertices), then
      held and cached on disk; a wear after that fits in 25 to 60 ms. No job is shown for it: a body mod's 20,000 vertices
      took 4 to 5 s in 3b, and would want one.*
    - *The gate on the game's bodies* (fv_parity `bodymap`; a man's body is fitted from the reference shaped by its clone
      of Genesis 8 Male): every vertex mapped and fold-free on all three; round trip median and p95 0.74 and 2.6 mm on
      `femalebody_1`, 0.67 and 2.4 on `femalebody_0`, 0.83 and 3.2 on `malebody_1`. That is three times CBBE's 0.23 mm
      median, on a body of a tenth the vertices, and under the 5 mm target.*
    - *On Genesis 9* (fv_parity `clearance`, the common fit before this to the common fit now; a piece's clearance from
      the skin against its clearance from its own body, cm, median [5%, 95%], then its edges stretched past 1.5 and
      shrunk under 0.5):*

      | Piece | Before | Now |
      |---|---|---|
      | Iron cuirass, f | -0.66 [-2.03, 0.97] on the 703 vertices near its carried skin; 310, 150 | -0.01 [-0.70, 0.73] on 1,739; 157, 29 |
      | Farm clothes, f | -0.16 [-1.98, 1.45] on 145; 63, 67 | 0.00 [-0.72, 0.65] on 605; 18, 1 |
      | Elven cuirass, f (carries no body) | no body to measure by | 0.00 [-0.46, 0.49] on 1,763; 110, 16 |
      | Iron gauntlets, f (against the old fit) | 0.03 [-1.18, 0.95] on 246; 328, 220 | 0.06 [-0.19, 0.51] on 1,506; 20, 108 |
      | Iron cuirass, m (against the old fit) | 0.13 [-1.75, 1.77] on 679; 223, 211 | 0.00 [-0.55, 0.78] on 2,029; 114, 45 |
      | Farm clothes, m (against the old fit) | -0.04 [-1.51, 1.93] on 102; 58, 60 | 0.01 [-0.22, 1.14] on 917; 35, 20 |

      *Vertices over 3 mm under the skin in a long stride stay where the body's weights put them: iron cuirass 20 to 23,
      farm clothes 3 to 5, elven cuirass 22 to 13; against the old fit, gauntlets 53 to 20, the man's cuirass 65 to 21 and
      his farm clothes 80 to 7. Iron boots are a draw (0 to 1): a boot keeps its foot's fit, and now has the game's foot
      to box it by where it had a sibling's arms.*
    - *Tests:* `Nif.APiecesGenderIsReadFromItsFolderAndItsName`, `Nif.APieceIsMatchedToTheWholeBodyItWasCutFrom` (as it
      is, at a preset, and not another body), `Nif.APieceThatCarriesNoBodyTakesItsOwnFoldersBodyOfItsGender`,
      `BodyMapFit.AWholeBodyIsReadAtItsCutBodysPreset`.*
    - *Not checked:* anything in the app; a body mod with its own outfits through this path (none is installed: 3b's
      CBBE and 3BA maps were of bodies unpacked by hand); how a preset far from the file's reads between the carried
      patches.*
    - *Look at:* with the game installed through the app, an "iron f cuirass" or "farmclothes01 torsof" on Genesis 9
      with Common fit on: its note reads "fitted through the common layer by the map of the female body it was made
      on", and it should sit as far off the skin as it does in the game, the waist and hips most changed.*
  - **the game's own bodies and outfits,** read from its archives (.bsa). A vanilla outfit's whole body is then at hand with no
    mod installed, so vanilla outfits go through a map: *built, the three items above;*
  - **UNP's gate,** when a UNP body is at hand (none was for 3b);
  - **hard pieces.** Skyrim files carry no rigidity groups, so plates, buckles and pauldrons bend with the fit today. A
    connected piece that is stiff by its weights (one bone, or the same weights throughout) moves as one, by its own best rigid
    fit, in the layer and in the direct fit alike. *Moderate;* the rule is measured on the installed armours first;
  - triangles paired back into quads, so cloth gets its shear (finding 32; the light copy's quad rings need them too): *built,
    above, where the cloth's settings are made rather than at conversion;*
  - pin maps from distance to the skin at rest (`figure/physics/cloth/proxy.cpp:62-79` has the rule), since Skyrim ships none:
    *built, above;*
  - a shape that can't be read, or isn't drawn (BSDynamicTriShape, effect shaders), skipped with a notice rather than failing the
    file. *Built 2026-11-10 (renderer 5f801a2): `File::skipped` names each with why, the wear's notices say which parts were
    left out and which an effect shader draws. Test `Nif.AShapeThatCantBeReadIsLeftOutNotTheFile`.*
- **G2's TriAx items, and same-generation items,** through the layer: G8.1 items on G8 at their own base shape.
- **VaM:** its alias table, with bind rotations baked into `orient` (rule 2).

**Out of this plan** (the user, 2026-11-09): glTF, VRM, FBX and Mixamo rigs. A garment from Blender is made over any body at all,
often without that body in the file, on a rig named anything, so it has no type to map. `docs/importer-plan.md` stays its own
plan for model files as props.

### 8. Growing the skeleton. One step each, Moderate to Hard.

- **Breast and glute joints.** They replace the physics plan's step 8 (breasts from the pectorals' weights, glutes as landmark
  patches). They either drive step 5's pectoral soft bones or are driven by them: the user's call (decision 8). Step 2's region
  split needs no joints.
- Then better shoulders and twists, and smoother joint bending.

Each is a spec change plus what reads it, measured against the figures it changes. Each bumps the spec's version, which the map and
garment keys carry.

## Decisions

1. The layer sits between formats; DAZ loading is unchanged (the user, 2026-11-08).
2. Nothing derived from Genesis or mod bodies ships or is committed; maps and garments live in the user's cache (the user,
   2026-11-08; "committed" added by the review).
3. **The reference body is Genesis 9's base** (the user, 2026-11-08). A body of our own was asked for on 2026-11-09 and dropped on
   2026-11-10: "Genesis 9 stays the one reference". "The design" records what was weighed.
4. Garments convert at first wear and are cached; converting at install is a later warm-up. *Proposed.*
5. The old fitter stays: as the direct fit for what has no body to map through, and as the fallback until the layer covers
   footwear, strands, rigid props and grafts (rule 8).
6. Cloth rest lengths come from the decoded cage, as they come from the fitted cage today. The alternative carries the authored edge
   lengths onto the decoded cage: slack on a smaller body, tension on a bigger one (not taken). The user, 2026-11-08.
7. Without Genesis 9's base the layer is off and the old fitter runs (the user, 2026-11-08).
8. Breast and glute joints relate to the physics plan's pectoral soft bones (driving or driven). *The user's call, at step 8.*
9. Converters run in-process, and .nif stays there. *Proposed; the user's call.*
10. Surface landmarks per topology (vertex indices only) may ship with the app. *The user's call under rule 7.*
11. No body mod (the user, 2026-11-09). Nothing may need a Skyrim body mod installed. A Skyrim outfit maps through the body it
    carries where a whole body of that type is at hand, and takes the direct fit elsewhere.
12. glTF, VRM, FBX and Mixamo rigs are out of this plan for now (the user, 2026-11-09).
13. **Nothing licensed ships** (the user, 2026-11-09). "The app that I'll ship, I don't want it to have any licensed assets
    besides our stuff maybe." The app ships no body, and no shape fitted onto a Genesis, mod or game body. The use it has to
    serve with nothing shipped: install Genesis 9, download a Skyrim outfit, wear it on Genesis 9. That is the direct fit today
    (rule 8). A map for a Skyrim type is made only on the user's machine, from a whole body found there, and kept in their cache.

## The record

What follows is what the plan was built on and what steps 0 to 3b built, kept as written at the time.

### The code as it was read (2026-11-08)

*Before any step. Steps 0 to 2 have since changed much of what it names; each step's note says what.*

**One vocabulary, many copies.** `wardrobe::parseBone` reduces Genesis 2/3/8/9 and Skyrim names to anatomical slots, mostly in
G9's words, each with a side and a twist flag (`figure/wardrobe/fit/bones.cpp:13-61`, `:76-133`). The exceptions:
- `collar` for G9's shoulder;
- `indexmc`… for the metacarpals;
- `metatarsal`.

`matchBone` maps a name onto a figure's bones through it, with a fallback chain (`:34-44`, `:135`). It is the de facto joint
vocabulary. Its users:
- retargeting (`figure/pose/retarget.cpp:91`);
- the ragdoll parts (`figure/physics/rig/figure_physics.cpp:20-29`);
- VaM (`figure/physics/vam/player.cpp:160`);
- the nif loader (`figure/nif/nif_wear.cpp:716`);
- the rigid transfer (`figure/wardrobe/fit/transfer.cpp:59-163`);
- the limb regions (`figure/wardrobe/fit/regions.cpp:11-34`);
- the item joint centres (`fitCenters`, `figure/dson/figure_loader.cpp:337-362`);
- the follower plan (`planLeaders`, `bones.cpp:170`, read by `PoseRig::addFollowers` at `figure/pose/pose_rig.cpp:145-152`);
- fv_parity (`figure/tools/fv_parity.cpp:941-1068`);
- contact, flesh, the procedural layers (`figure/materials/procedural.cpp:78-101`), shape sliders and heels.

It knows names only: no hierarchy, no joint meaning, no rest frame. Twist is a regex. Other tables repeat parts of it and disagree:
- `nextSlots` (`transfer.cpp:23-31`): each joint's aim joint;
- `partSlots`/`mergedSlots` (`figure_physics.cpp:20-29`);
- `limbOfBone` (`regions.cpp:11-34`);
- the Pose tab's `groupOf` regexes (`pose_rig.cpp:43-74`);
- two generation detectors (`generationFromBones`, `figure/wardrobe/fit/generation.cpp:69-102`; `sourceFigureFile`,
  `retarget.cpp:258-285`);
- heel's `footish` (`figure/wardrobe/fit/heel.cpp:19`);
- VaM's Genesis 2 controller table (`player.cpp:19-30`);
- the app's mirror table (`src/lib/poseMirror.ts`) and its folder readers of generation (`src/lib/libraryTargets.ts:21`,
  `src-tauri/src/metadata.rs:375`).

**The rest convention.**
- **DAZ** (`figure/dson/rig.cpp:140-151`) and **Skyrim** (`nif_wear.cpp:694-807`) bind with each joint at identity world
  rotation, joint axes kept as `orient`, centimetres, Y up. Retargeting's world-delta copy works only under it
  (`retarget.cpp:491`).
- **VaM** clips are converted into it at read: mirrored, metres to centimetres, turns re-based from G2's T-pose
  (`figure/physics/vam/player.hpp:17-23`). That is the pattern for baking other rigs' bind rotations.
- **Rotation order:** channels apply the DAZ order string reversed (`figure/math/xform.hpp:352-359`, `pose_rig.cpp:115`), while
  `orientation` uses it unreversed (`pose_rig.cpp:113-114`).
  - The comments contradict each other (`xform.hpp:352` against `figure/scene/graph.hpp:38`).
  - The tests only round-trip against themselves (`tests/figure/test_retarget.cpp:46`).

**How a garment from another generation is fitted today** (`figure/wardrobe/fit/fit.cpp:102-233`), before it is bound:
1. **Bone transfer.** Each item bone is moved rigidly onto the matching figure joint. It is turned toward the next joint and
   stretched by the length ratio, clamped to 0.8-1.25 (`rigidPlan`, `transfer.cpp:75-162`). Vertices blend those moves by weight
   (`rigidPositions`, `:165`).
2. **The base body** goes through the same transfer (`fit.cpp:132-150`). It is a fixed file per generation
   (`figure/wardrobe/fit/bases.cpp:12-25`), or, for Skyrim, the body the .nif carries (`LoadResult::sourceBase`).
3. **Base onto target.** That base is bound to the target body by nearest point (`fit.cpp:155-159`). Between G3 and G8/8.1 the
   search is skipped instead and the change is taken vertex for vertex (`transfer.cpp:285-289`). The files disagree with that
   (finding 8).
4. **Shape correction.** Each garment vertex is bound to the moved base by nearest point and takes the base point's change:
   - at full weight within 1.5 cm, falling to nothing beyond 5 cm;
   - smoothed by 8 passes and capped at 6 cm (`shapeCorrection`, `transfer.cpp:278-347`).
5. **Footwear** skips the shape correction and gets a box fit of the foot (`fit.cpp:161-206`, `transfer.cpp:361-416`).
6. **Push-out.** What ends up under the skin is pushed out by up to 2 cm (`fit.cpp:67-71`,
   `figure/wardrobe/fit/collide.cpp:24-58`).

Nearest points are not one-to-one in the armpits, crotch, gluteal fold and under the bust. The torso binds to any limb: an
unlimbed item vertex gets mask 0 (`regions.cpp:122`), and `SurfaceIndex::triOk` accepts any triangle for it
(`figure/physics/collide/surface_index.cpp:87-98`). A big CBBE bust onto Genesis 9 exceeds the 6 cm cap. None of the fit's
searches are cached (`fit.cpp:69`, `:158`; `transfer.cpp:312`). `shapeCorrection`, `limbBox`, `regionOf`, `loadBaseCage` and
`fitItem` as a whole have no tests.

**Genesis 9 ships clone morphs of every older Genesis.** `data/DAZ 3D/Genesis 9/Base/Morphs/Daz 3D/Clones/` holds:
- CloneGenesis, CloneGenesis2Female/Male, CloneGenesis3Female/Male, CloneGenesis8Female/Male;
- each covers all 25,182 of G9's vertices, with deltas of up to 12.2 cm (CloneGenesis8Female, checked 2026-11-08);
- Genesis 8 Female has a CloneGenesis9.

With a clone at 1, G9's mesh takes the older body's shape. Nothing in `figure/` reads them.

**How a worn item poses.** Each item bone follows one figure bone and copies its *local* turn (`PoseRig::addFollowers`,
`pose_rig.cpp:130-167`; `apply`, `:611-665`). That reproduces the body only when the item's chain mirrors the figure's, and every
figure joint along it has a follower. The rigs differ in where they keep twist:
- G3, G8 and G8.1 put it in the chain (bend → twist → next limb);
- G9 and Skyrim hang twist helpers at the side;
- G2 has none.

Skyrim has three spine bones to Genesis' four. **So worn items from another generation lose turns today** (findings 9, 18 and
22, step 1).

**How a worn item follows shape.** Every conforming part is bound to the body's unmorphed cage: three body vertices and barycentric
weights per item vertex (`SurfaceBinding`, `figure/wardrobe/bind.hpp:13-21`). The binding is cached by content
(`figure/wardrobe/bind_cache.cpp:85-228`).
- Every body target, dials and joint correctives alike, is projected through it as a translation (`projectTarget`,
  `figure/wardrobe/follow.cpp:72-170`).
- An item that ships its own copy of a morph uses the copy.
- Morph following is linear in weight (`figure/morph/morph_set.cpp:1205-1277`).
- Fit and bind both use the unmorphed body, so a character's shape is never applied twice (`fit.cpp:124`,
  `figure/figure_wardrobe.cpp:503-507`).

**`SurfaceBinding` is already an address on a body,** and so is the cloth's `Ride`: a face, barycentric weights and an offset in the
face's frame (`figure/physics/cloth/ride.cpp:12`, `:91`, `:241-259`; 20k vertices in 0.57 ms). Everything downstream of the bind
consumes `SurfaceBinding`, and needs no change if the layer produces one:
- morph followers;
- soft flesh (`WornItem::follows`, `src/fv_host_physics.cpp:717-741`);
- grafts and rigidity groups.

`Ride`'s frame is flat per face (the first side, `ride.cpp:12-30`), so an offset of a few cm decoded through it jumps from face to
face.

**Cloth takes any source.** `cloth::Surface` (`figure/physics/cloth/surface.hpp:18-90`) is a skinned cage plus per-vertex settings,
with nothing Genesis-specific in it. `dson::DforceData` (`figure/dson/dforce.hpp:34-76`) is in effect the cloth section of a
garment format. Items with no settings get DAZ's defaults (`defaultDforce`, `figure/dson/dforce.cpp:599-633`).
- Shear rows come only from quads (`figure/physics/cloth/model.cpp:299-305`); bend rows come from any shared edge (`:309-326`). So
  all-triangle sources hang stiff (finding 32).
- The cloth's rest is the fitted cage with every dial and corrective in it (`cloth.cpp:414-419`).
- Weights must stay invertible: the drape, collider and contact inverse skins give up on a near-singular blend (`drapeDelta`,
  `figure/physics/skin.cpp:14-21`, `:376-437`).

**Docs.** No plan covered the fitter, the bone table or retargeting. What is known sits in `docs/improvements.md` rows (`:775`
retargeting, `:778` follow flesh, `:891` busts), in header comments and in the physics plan's consumers.
`docs/importer-plan.md` (not started) plans `fv_import` as a separate process for model files, and keeps VRM's humanoid bone map
for later (`:140-144`). It doesn't know about .nif yet (finding 46).

### 0. Fixes found while mapping. Easy to Hard. No wire change.

Each fix is its own commit. Numbers are the findings' numbers from the 2026-11-08 read. Every one was confirmed by a second reader,
except 33, which was refuted and isn't listed. Severity is the skeptic's.

**Order:** 0a, 0b, 0c (finding 8), 0d, 0e, 0g1, then 0f-0s by severity; 0h after 0c, 0i after 0a.

**0a. Identification. Easy.** Findings 4, 24, 40 and 43 (one cause, found four times), and inspection M36's second trigger
(`docs/vertical-inspection-2026-10-30.md:706-713`). Mark M36 done when 0a and 0h are both in.
- *The bug:* `identifyGeneration` trusts the path before the conform target and the bones (`generation.cpp:104-111`).
  - G8 pieces inside a G9 product folder are read as G9. Six of the user's items are: Queen's outfit for GF9's Hoodie, Skirt and
    Skirt open GF8, under both `/Genesis 8/` and `/Base/`.
  - A bare `8_1` anywhere in a path makes a .nif "Genesis 8.1" (`generation.cpp:51`).
  - A Skyrim piece skinned only to hands, head or neck isn't recognised as Skyrim at all. The regex needs pelvis, thigh, calf,
    `Spine ` with a space, upper arm or clavicle (`generation.cpp:75`). Such a piece isn't fitted and doesn't follow the pose.
- *The fix, as built (2026-11-08):*
  1. bones only one generation has decide: any `NPC ` bone for Skyrim, `l_thigh`-style limbs for G9, `lHeel` for G3, plain
     `lThigh` for G2. Bend/Twist limbs and a lower/upper chest, abdomen or neck mean G3 or G8 and only narrow it;
  2. then what the item says it was made for: its figure node's `presentation.preferred_base` ("/Genesis 8/Female", on about 88%
     of the library's figure nodes), or Skyrim for a .nif (`dson::Item::madeFor`);
  3. then the conform target, then the path: the first of 2-3 that the bones allow, else G8 for G3/G8 bones.

  The plan had the statement before the bones; built, bones that only one generation has win, since they are what the item is
  rigged to. Also:
  - `8_1` is anchored: `genesis\s*8\s*[._]\s*1` or a `(fe)male 8_1` / `8_1` folder, so "Genesis 8/Female 8_1" stays G8.1 and
    "Skirt08_1.nif" doesn't;
  - `classifyDaz` and the props topic (`figureGeneration`) call the same `identifyGeneration`.
- *Gate, run:* a one-off Python port of the old and new rules, not kept, over every wearable .duf in the library (2,115 items)
  changes 20:
  - the six Queen's outfit pieces, G9 → G8;
  - TFD Bunny's G9 hair, G8.1 → G9 (a bare `8_1` in its files);
  - items taking their `preferred_base`: Conrad's and MGAB Hope's G8.1 brows and beards (G8 → G8.1); TFD Bunny's lashes and
    Xivon's choker and eye mask (none → G9); five Scene Builder G2 outfits (none → G2).

  A plain `lShldr` for G2 was tried and dropped: it made four Genesis 1 items (Santa Baby) G2, which no finding asked for.
- *Tests:* `Fit.BonesAndWhatAnItemSaysComeBeforeItsFolder`, `Fit.AnItemSaysWhatItWasMadeFor` (the Box Shirt fixture's
  `preferred_base`), and the .nif's `madeFor` in `Nif.WornAsOneItemOnItsBodyWithItsTexturesInTheLibrary`.
- *Severity:* high for 40; medium for 4 and 24; low for 43.

**0b. Base bodies. Easy.** Findings 2, 3 and 16.

*Built 2026-11-08 (renderer de3a2ff), awaiting a look: as described. `dson::jointWeights` is the shared TriAx reader; ShapeOptions' `near`/`far` became `inner`/`outer` (windows.h defines them away). Test `Fit.BaseBodiesByGenderSkinnedAndInstalledLater`.*

- *The bugs:*
  - The male hint's regex `male(?!.*female)` matches inside `Genesis8Female.dsf`, so male items are measured against the female
    base (`bases.cpp:33`). This hits all four generations.
  - Genesis 2's base reads no skin, because its 80 joints carry only TriAx `local_weights` (`bases.cpp:121`). So its shape
    correction compares a moved garment with an unmoved body.
  - A missing base is cached until restart (`bases.cpp:174`).
- *The fix:*
  - per file, "male" and not "female";
  - move rig.cpp's TriAx fallback (`figure/dson/rig.cpp:202-223`) into a shared helper that bases.cpp calls;
  - clear the base cache beside `Store::clearShared()` when content changes (`src/fv_host.cpp:64-68`).
- *Severity:* medium, medium, low.

**0c. `sameTopology` is true only for G8 with G8.1. Easy.** Finding 8.

*Built 2026-11-08 (renderer 94d19e7): one generation, or G8 with G8.1; callers still check vertex counts (a female and a male mesh differ).*

- *The bug:* G3 and G8 have different vertex counts (17,418 against 16,556 for the females) and no polygon in the same order, yet
  `sameTopology` treats them as one (`generation.cpp:22-26`). Output is right today only because a size guard catches it. It
  skips the shared base-to-target search, and 0h would build on the wrong claim.
- *The fix:* require the same family and equal vertex counts; update `tests/figure/test_wardrobe.cpp:1219`.
- *Severity:* low.

**0d. Pruned skeletons aim like full ones. Easy.** Finding 0.

*Built 2026-11-08 (renderer ffb6e48), awaiting a look: `rigidPlan`'s `whole` is the base cage's skeleton, a Skyrim outfit's body included. Test `Fit.APrunedItemsLimbTurnsByItsBasesJoint`.*

- *The bug:* `rigidPlan` looks for each bone's aim joint only in the item's own skeleton (`transfer.cpp:132-152`).
  - 30% of 378 sampled G8F items lack one somewhere (dresses without a shin, pants without a foot). Their limbs keep the parent's
    turn and stretch, while the base is planned from the full skeleton.
  - A G8F dress on G9 lands its thigh panels about 5 cm off at the knee; pants hem about 4 cm high (reader's figures).
- *The fix:* take aim joints from the base skeleton when the item lacks them.
- *Severity:* high.

**0e. Still poses retarget. Easy.** Finding 19.

*Built 2026-11-08 (renderer 70dd166), awaiting a look. Skipped controls are the file's that neither the figure nor the source skeleton has. The base .dsf read on the app thread was not timed; it is the same read an animated file already made. Test `Retarget.aStillPoseForAnotherGenesisIsRetargetedToo`.*

- *The bug:* only animated pose presets go through the retarget (`src/fv_host_looks.cpp:176-203`). A G8 still pose on Genesis 9
  moves only hip, pelvis and head.
- *The fix:*
  - retarget whenever the file doesn't name the rig's bones (`namesRigBones`);
  - keep `applyPosePreset` when it does: it also handles geograft visibility;
  - hold a clip only when the file is animated;
  - report skipped controls from `clip.skipped`.

  The first retarget per generation reads the base .dsf on the app thread (`figure/figure.cpp:655`). Time it, and move the read to
  the loader worker if it takes more than a frame.
- *Severity:* high.

**0f. Pose tab groups. Easy.** Findings 21 and 41.

*Built 2026-11-08 (renderer abf81a4): `parseBone`'s token and side, the leg tried before the arm. Test `PoseRig.BonesAreGroupedByWhatTheyAre`.*

- *The bug:* G9's toes are listed under the arms, and its pectorals, eyes and ears under Other (`pose_rig.cpp:43-74`).
- *The fix:* group from `parseBone`. Step 2 keeps the test as a regression test.
- *Severity:* low.

**0g1. The Skyrim skeleton is the whole tree. Moderate.** Finding 23.

*Built 2026-11-08 (renderer 5850655), awaiting a look, narrower than planned. 0d already gives the fit the body's skeleton for the joints a garment lacks, which was the thigh symptom. What was built: every node named as a Skyrim bone is kept, skinned or not; the height scale measures from the head, else the neck, else the chest, to the feet, on the outfit or its body and the figure alike, with a note when nothing can be measured. Not built: merging a sibling file's body skeleton into the garment's, and reading an installed skeleton mod. Test `Nif.ItStandsAsTallAsTheFigureByTheHighestJointBothHave`.*

- *The bug:* the item skeleton is only the skinned bones and their ancestors (`nif_wear.cpp:96-156`).
  - On Helga's dress the right thigh is aimed and stretched onto the figure while the left is only moved, about 4 cm apart at the
    knee.
  - The base gets its own, fuller skeleton, so it moves differently from the dress.
  - `standingHeight` needs the head and both feet, which no Helga piece has. So the height scale stays 1, and a piece with no body
    stays about 6% oversize on G8F.
- *The fix:*
  - keep every node of the file's tree that maps to a joint;
  - use one skeleton for the garment and its base;
  - take the standing height from it. When the file has neither head nor feet, use the installed body mod's skeleton
    (`meshes/actors/character/character assets/skeleton*.nif`), else say so in the note.
- *Severity:* high.

**0g2. Skyrim skin space and weights. Hard, or folded into step 7's Skyrim converter.** Finding 28, and the skin-space caveat.
- Keep per-shape binds rather than the first shape's.
- Bring skin space to one space with NiSkinData's overall transform.
- When NiSkinData has no weights, take the vertex buffer's own weights rather than the partitions', which count a shared vertex
  twice.
- *Severity:* low.

*Built 2026-11-10 (renderer 517aaff), awaiting a look.*
- *Skin space:* a shape's vertices and binds are brought out of the skin's own space by the inverse of NiSkinData's overall
  transform, which NifSkope and Outfit Studio read as leading from the file's space into the skin's.
- *Binds:* one bind for the file, per bone (`bindOf`). The game poses every shape by one skeleton, so a shape bound with a bone
  somewhere else doesn't show as its vertices lie: its vertices are carried from its own bind to the file's by their weights
  (`placed`). Where shapes differ on a bone, the bind that agrees with the file's node tree is the file's, else the first
  shape's. Two binds are one within 0.05 units (0.7 mm), a tenth of a degree and a thousandth in size. The garment and the body
  in its file share the bind, so the fit measures them in one pose.
- *Weights:* NiSkinData's lists where it keeps them, else the vertex data's own (four a vertex, indices into the skin's bones),
  else the partitions', where a vertex two partitions share takes the first's.
- *On the installed outfit* (Helga, 11 files, 12 shapes): every skin space is the file's own and no shape is bound elsewhere,
  so nothing moved but the weights' source: clearances changed by 0.03 cm at most. The cases this is for are files not built
  in Outfit Studio; none is installed, so it stood on the tests alone until the game's own meshes were read (step 7, "the
  game's own outfits installed"): 2,621 of their 3,684 skinned shapes are in a skin space of their own, and with that
  undone their binds sit on the file's node tree in all but 70 of 3,497 files, which is what says the transform is read the
  right way round. 16 files have shapes bound apart, by 0.55 units (0.8 cm) at most.
- *Not done:* a body found in a sibling file keeps that file's bind, not the garment file's.
- *Tests:* `Nif.WeightsComeFromTheVertexDataWhenTheSkinDataKeepsNone`, `Nif.AVertexTwoPartitionsShareIsWeightedOnce`,
  `Nif.AShapeInItsOwnSkinSpaceStandsWithTheOthers`, `Nif.AShapeBoundInAnotherPoseIsCarriedToTheFilesBind`.

**0h. Grafts across topologies. Easy.** Finding 42, and inspection M36's first trigger.

*Built 2026-11-08 (renderer 3a90940), awaiting a look: by the graft's own `vertex_count` and `poly_count` against the body's, which also tells a female mesh from a male one; a file without them is taken at its word. M36 is marked done. Test `Wardrobe.AGraftForAnotherMeshHidesNothingByNumber`.*

- *The bug:* a graft worn on another topology still hides body polygons and welds its seam by its own figure's numbering
  (`figure_wardrobe.cpp:532-533`, `:965-970`).
- *The fix:* drop both with a notice unless the graft's figure and the wearer share a topology (0c's rule). Gate the pairs where
  prepareWear's bind job runs, and the hidden polygons at commit.
- *Tests:* a G3 graft on G8 hides no polygons by number.
- *Severity:* medium.

**0i. Smart props across generations. Moderate.** Finding 5. After 0a.

*Built 2026-11-09 (renderer 98f758f), awaiting a look: `FitDetail::mountFrom` holds each object's joint centre on the source base; the commit mounts the prop there under the bone `matchBone` names (also when the item's generation is unknown). An item with no skinned mesh now skips the refit and the base-to-figure search, with a note saying it was carried or, its base missing, not. Test `Fit.APropHungFromABoneKeepsItsPlaceOnTheJoint`.*

- *The bug:* a prop hung from a bone isn't aliased (`figure_wardrobe.cpp:749`).
  - G8 glasses on `head` sit about 9 cm high on G9.
  - A prop on `lHand` finds no hand and doesn't follow; the notice wrongly says the figure has no lHand.
- *The fix:*
  - alias the bone with `matchBone`;
  - carry the mount from the source base skeleton's joint centre to the target's. A prop has no rig of its own, so the centre comes
    from the source base;
  - a prop with no conclusive bone takes its generation from 0a's conform target or path;
  - when nothing moved, the note says so.
- *Severity:* medium.

**0j. The Skyrim installer. Easy.** Findings 25 and 29 (code from 2026-11-08).

*Built 2026-11-08, awaiting the user's look:*
- *A Skyrim archive whose mod name resolves to a folder another product holds takes the name of what it came in: the archive's
  name with Nexus's numbers off, numbered if that clashes too. The same product again (a reinstall, another version) keeps its
  folder.*
- *Names and FOMOD paths are cut from the original string, never at a lowercase copy's offsets.*
- *Tests: `installs_a_skyrim_mod_in_a_folder_of_its_own` (a third archive of the same inner name),
  `names_with_letters_that_change_length_when_lowercased`.*

**0k. Worn-item upkeep. Easy.** Findings 11, 17 and 38.

*Built 2026-11-08 (renderer 8e98ba0), awaiting a look. Tight hiding re-runs when `MorphSet::dialVersion` moves (dials someone sets, not the driver's correctives or hidden channels) once `MorphSet::landing` is false, rather than on mesh changes. The dial filter is by name (`dson::adjustmentMorph`: FBM/PBM/FHM/PHM copies and FID_ helpers), not `MorphInfo.helper`, which would read every own morph file at a wear. Tests `Listing.ARootedOrClimbingFolderListsNothing`, `MorphNames.AnItemsAdjustmentsAreDialsAndCopiesAreNot`.*

- **Tight hiding.** Skin hidden under a Tight garment is never re-checked after a dial changes what it covers, which leaves holes
  (`figure_wardrobe.cpp:1321`).
  - *Fix:* reset `tightChecked` and the item's `#tight` key when the item's own collision mesh changes by a morph, or a body shape
    dial changes.
  - Not on every body change: poses drive correctives, and coverage would re-run after every settled pose.
- **Rootless parts.** A part with no definition file lists `<drive>:\Morphs` as its own morphs (`figure_wardrobe.cpp:250`).
  - *Fix:* skip own morphs when `defFile` is empty, and make `listFiles` refuse a rooted path, as `Library::find` does
    (`figure/dson/store.cpp:305-308`).
- **Adjustment dials.** The filter turns hidden helpers (`FID_Genesis9`, in 83 items) and G3/G8 copies into dials
  (`figure_wardrobe.cpp:109-114`).
  - *Fix:* read `MorphInfo.helper` (`figure/dson/morphs.cpp:159-160`, `:180-181`) and the G3/G8 prefixes.
- *Severity:* medium, low, medium.

**0l. Cloth upkeep. Easy to Moderate.** Findings 30, 31 and 34.

*Built 2026-11-09 (renderer ba91ddd), awaiting a look. Rebuilds: a Live job keeps every mesh it was made from (`Job::from`, strand hairs too) and a change to any other is ignored. Caches: the copies are keyed by mesh, vertex count, faces and flags and `MorphSet::dialVersion()`, not the rest shape; a collider's copy remembers the cloth edge it was made for and serves one within 5%; nothing is kept while `landing()`. One queue: a GPU solver that says `ownerThreadOnly` sets `m_gpuOnThisThread`, the Live job is made again without the proxy, and later Live-GPU jobs refuse it from the start. Tests `Dforce.aCollidersCopyIsMadeOnceForEveryPoseAndAgainForADial`, `Dforce.liveOnAGpuWithOneQueueMeetsTheBodyAsItself`, lashes in `liveStartsUnderAPlayingClip…`.*

*Measured 2026-11-09 in the headless renderer (HID Kelly in the Charming Witch outfit, Settle, three poses): the first settle makes four copies in 364-372 ms of a 383-392 ms prepare on the app thread; before, every settle at a new pose made them again. That run found the hat, which has no skin and hangs from the head, made again at every pose (21-24 ms): its copy was keyed by its rest shape, which moves with the bone. Copies are now kept by the mesh each slot was made from (`Job::slotSource`, renderer 32625b3, test `Dforce.aPropsCopyIsKeptAsTheBoneItHangsFromTurns`), and a settle at a new pose prepares in 26-29 ms.*

- **Rebuilds.** Live rebuilds and re-settles when a mesh outside the simulation changes, such as a hair or lash dial that moves no
  bones (`cloth.cpp:267`). *Easy.*
  - *Fix:* ignore changes to meshes outside the job's slots and its `job->hairs` strands. Simulated strand hair still re-settles.
- **Caches.** The collider and light-copy caches miss at every new pose, so simplification re-runs on the app thread, about 0.2 s a
  settle (`cloth.cpp:664`). The cache holds only the last job's keys. *Moderate.*
  - *Fix:* key by topology, flags and the dial generation, not the pose's correctives. A new pose then reuses the copy, and a dial
    makes a fresh one.
- **One queue.** On a GPU with one queue, Live skips the out-of-body hold for a proxy job (`cloth.cpp:1133`). *Easy.*
  - *Fix:* refuse the proxy there.

**0m. Fit and collider costs. Easy.** Findings 13, 14, 15 and 44.

*Built 2026-11-09 (renderer be6da72), awaiting a look. The fitter's four searches (`fit.cpp` collide and the base-onto-target pair, `transfer.cpp`'s two) go through `cachedBindToSurface`; `bindToSurface` has an overload taking a prebuilt `SurfaceIndex`, which the collider uses for the body's rest (once a pass) and for what lies under each item (once for its passes); `skinLocal` runs on the pool, bit for bit the serial result; `Collider::prepare` is timed (`collider: prepare`). bind.cpp changed, so every cached binding is searched once more. Tests `BindCache.AShapeCorrectionReadsItsSearchesBack`, `Wardrobe.ABodyIndexedOnceBindsAsItsArraysDo`, `Dforce.aCageSkinnedOnThePoolIsTheOneThreadsBitForBit`. Not done: moving the rest of `prepare()` off the owning thread.*

*Measured 2026-11-09 (the same run as 0l's): a refit Genesis 9 bra on HID Kelly fits in 99 ms fresh and 59 ms on the next scene open, with its searches read back (16-18 ms within a session, the base cage held too). The collider's prepare is 8.3-11.4 ms a pass on the app thread: converting each mesh's skin (`cageSkin`) 3.7-5.3 ms, the skinning (on the pool) 2.0-2.8, the limbs 1.1, the morphed cages under 1 (it logs `collider: the cages`, `their skins`, `their limbs` where they pass 1 ms). The skin's conversion and the limbs depend on the mesh alone: kept per mesh, they would take about half of it off.*

*Follow-up built 2026-11-09 (renderer ca19a2c), awaiting a look: `Collider::kept` holds each mesh's converted skin and limbs while an xxHash of its influences, bones and bone names stays the same, and lets go of what no pass took. The same run on Kelly: a pass at a new pose prepares in 4.5-5.4 ms (the skinning 2.2-2.7), the first after a wear in 10.7 (it logs `collider: their skinning` and `skins and limbs made again`). Test `Collider.aSkinKeptFromTheLastPassIsMadeAgainWhenItChanges`.*

- None of `fitItem`'s searches use the bind cache (`fit.cpp:69`, `:158`; `transfer.cpp:312`). The base-onto-target search is the
  same for every item of a generation on a figure: use `cachedBindToSurface`.
- The collider rebinds each item's rest clearance every pass (`figure/wardrobe/collider.cpp:298`). It also rebuilds the body-rest
  index once per item, and the "under" index on every push pass. Let `bindToSurface` take a prebuilt `SurfaceIndex`.
- The collider skins the body and every garment on the render thread at each pass start (`collider.cpp:242`). Parallelise
  `skinLocal` first; time `prepare()` before the rest.
- *Severity:* low each. They pay on every scene open and after every pose edit.

**0n. Retarget leftovers. Moderate.** Finding 20.

*Built 2026-11-09 (renderer e55d136), awaiting a look: `retargetClip`'s `shown()` rebuilds each matched bone's local from the channels it will get (its own axes, clamped as setMany clamps) before the bones below are solved, so the hand makes up a held elbow or what a twist bone couldn't take. Test `Retarget.whatABoneCantTakeTheBonesBelowMakeUp` (23° and 4° off before).*

*Measured 2026-11-09 with `fv_parity`, built before and after: 3D Sugar's Genesis 9 poses (Long Strides, Running, Hand On The Head) on HID Kelly, the hands 0.2-4.0° off to 0.0; Mocap Online's Strut on Mirel, the right leg past Genesis 9's thigh limit, shin 1.85° to 0.00, foot 1.83 to 0.32, toes 1.07 to 0.27, and nothing is written past a limit any more (`pastLimitsDegrees` empty); the Relaxed walk unchanged. The worst limbs stay the forearms (the elbows' hinges lie apart, up to 4.8° on Hand On The Head) and the Strut's thigh at its limit (2.4). New: Genesis 9's five left toes turn about 1° on the Strut though it holds them, making up the foot held at its limit (`heldButTurnedDegrees`; Genesis 8's toes did as much the other way before). The face isn't turned.*

- *The bug:* where `fitAxes` runs on a top bone missing a bend axis (G8's ForearmBend), the remainder dropped on the twist-only
  bone isn't made up below. Target limits aren't respected while solving (`retarget.cpp:497`).
- *The fix:* rebuild each bone's local from the channels it will actually get before solving its children.
- *Severity:* low.

**0o. Joint centres during a wear. Moderate.** Finding 10.

*Built 2026-11-09 (renderer 5e5cd31), awaiting a look: `PreparedWear::centres` records the figure's joint centres the wear was prepared against; `FollowPlan::builtAt` takes away the offset the item was built at, and a difference moves the follower's rest and re-binds the skins. Test `Wardrobe.ADialTurnedWhileAWearPreparesMovesItsJointsToo` on a new Box Hood fixture.*

- *The bug:* a dial that moves joint centres while a slow wear prepares leaves the item's joints at the old centres for good
  (`pose_rig.cpp:161`).
- *The fix:* record the snapshot's centres in `PreparedWear` and reconcile them at commit.
- *Severity:* medium.

**0p1. Skyrim biped slots. Easy.** Finding 26.

*Built 2026-11-08 (renderer 56ebbdd), awaiting a look: `Shape::bodyParts` from BSDismemberSkinInstance; slot 37 without 32 makes the item footwear (`dson::Item::region`), a boot when it has slot 38 or a calf bone. The name rules also read an underscore as a space, so "Helga_boots_1" is a boot by name too. Test `Nif.APieceOnTheFeetsSlotIsFootwear`.*

- *The bug:* BSDismemberSkinInstance's partitions aren't read (`figure/nif/nif_file.cpp:373`). Bone counting can never class
  Skyrim footwear (foot 4 against other 4), so `HelgaBoots_1.nif` or `feet_1.nif` would be bent as body.
- *The fix:* slot 37 without 32 is footwear, read ahead of the name rules.
- *Severity:* medium.

**0p2. Skyrim hard edges. Hard.** Finding 27.
- *The bug:* welding by exact position drops the file's hard edges, so gems and plate edges come out as blobs. It also cancels the
  normals of back-to-back faces.
- *The fix:* a normal-group layer in the mesh build, kept through every recompute after skinning, morphs and drapes.
  `NormalWelder` welds across UV splits by design (`figure/mesh/normals.hpp:3-5`), so the UV-seam pattern doesn't carry over.
- *Gate:* the normal recompute's time on 1TEST unchanged within noise.
- *Severity:* medium.

**0q. Docs. Easy.** Findings 45 and 46.

*Done 2026-11-08: the row in `docs/improvements.md`, the importer plan's two lines, the physics plan's opening line, its
`identifyGeneration` line and step 16's heading.*

- **`docs/improvements.md`:** add a row for the .nif wear and the mod installer, with what was left out (LE, weight blending, SMP,
  .bsa, plugins).
- **`docs/importer-plan.md`:**
  - `:49` lists the model extensions without .nif;
  - `:40` should say .nif goes to `wear()` and is parsed in-process.
- **`docs/physics-plan.md`:**
  - `:21` still says nothing is built;
  - `:126` cites `generation.hpp:32-34` and says bones decide; now `:33-36`, path first;
  - step 16's heading ("### 16. VaM Timeline clips. Moderate. Next free protocol. Any time after 4 and 6.") was merged into
    step 15's text by commit 40aa511.

**0r. Morph following upkeep. Moderate.** Findings 35, 37 and 39, and the same-generation rule.

*Bone-driven correctives and own copies built 2026-11-09 (renderer 07d6d94), awaiting a look. An item's own corrective files (`dson::hiddenMorph` names) join the joint-corrective load after the figure's own, only for names the figure has neither a channel nor a Morphs file for (DAZ's `-0x...` tag taken off), with their formulas added once a name; a refitted item uses neither its correctives nor its own copies. Test `Wardrobe.AnItemsOwnCorrectiveFiresOnTheFiguresBone`. Not built: scene-file items, the projection index.*

*Scene-file items built 2026-11-09 (renderer 33709c0), awaiting a look: `Figure::load` calls `followSceneItems`, which binds every conforming part a scene file brings (`bindParts`, `projectParts`, the wear's own steps factored out) and gives each a follower through `followBody` and `addAdjustments`, as `commitWear` now does too. A channel the scene set the item's own copy in stays the item's; an item of another generation (`generationsOf` on its source file) keeps neither its copies nor its correctives; a scene's geograft now hides the skin under it. On DAZ's Tutorials Sample Scene 02 the step costs 86 ms on the first open and 47 on the next, of a 0.6-1.0 s `Figure::load`. Test `Wardrobe.AnItemTheSceneFileBringsFollowsTheBodyAsAWornOneDoes` on a new Box Figure Dressed fixture.*

*The projection index, measured 2026-11-09 and not built: in the same runs (Kelly in the Charming Witch outfit, the tutorial scene) a projection costs 0.01-0.5 ms (`project: item verts`, 0.06 ms mean over 167 on the scene), a wear's batch made ahead 0.1-1.7 ms on the pool, and each is made once per item and target, the projections kept. An index from body vertex to bound item vertices would hold three entries per item vertex (megabytes on a strand hair) to save that. Worth it only if a figure with a dense hair and many correctives shows otherwise.*

- **Bone-driven correctives.** A vendor corrective whose name the figure lacks is dropped, with its bone-driven formula
  (`figure_wardrobe.cpp:977`). MUO Sweater on Genesis 9 loses 41 of its 88, mostly twists (`body_cbs_forearm_x80p_r` is the
  forearm twisted +80°). Its elbow bend, which shares a figure name, already works.
  - *Fix:* add each such file's formulas to `driver->graph` and register its target as a hidden channel bound to the item mesh.
- **Scene-file items.** Items a DAZ scene file brings get no binding or follower. They skin with the bones, but no JCM, unset dial
  or soft flesh reaches them (`figure_wardrobe.cpp:191-196`).
  - *Fix:* factor the bind and follower block out of `commitWear` (`:912-971`) and call it from `Figure::load`.
- **Own copies.** Own copies of a morph are used across generations: a G3 item's copies are used on G8, though authored on G3's
  T-pose (`figure_wardrobe.cpp:936-958`).
  - *Fix:* use them only within the item's generation (0a's rule).
- **Projection cost.** Add a reverse index from body vertex to bound item vertices, so a projection costs the target's support,
  not the item's size (`follow.cpp:108`).
- *Tests:* MUO Sweater's `body_cbs_forearm_x80p_r` fires on G9 at +80° twist; a scene-file dress follows Body Heavy.
- *Severity:* medium, medium, medium, low.

**0s. Old-fitter shafts and strands. Easy.** Findings 6 and 7. The old fitter stays for users without the G9 base, and as the A/B,
so it should be right.

*Boot shafts built 2026-11-08 (renderer 6cea832), awaiting a look: `fadeByFoot` (test `Fit.ABootsShaftTakesTheCorrectionItsFootDoesnt`); no test fits a whole boot yet. Strand hair not built: Moderate rather than Easy, since `shapeCorrection` and `collide` both need a per-strand path.*

*Strand hair built 2026-11-09 (renderer 71e9730), awaiting a look: `shapeCorrection` (given `ShapeInputs::lineStart`/`lineVerts`) and `pushOutOfBody` (the fitter's collide, now public) bind strand hair with `bindStrands` at `kStrandReach` (3 cm, moved to bind.hpp); a point within reach takes all of the correction at its bound point, and one further out takes what the point its strand last touched the body at takes (`strandLeaders`), so a strand moves whole and its searches stop at the reach. Tests `Fit.AStrandTakesTheCorrectionOfWhereItTouchesTheBody`, `Fit.AStrandsRootPushedOutOfTheBodyTakesTheStrandWithIt`. Not done: a smoothing along each strand (none was needed in the tests), and no real hair was timed.*

- **Boot shafts.** Run `shapeCorrection` for eBoot and eBootThigh, blended by (1 − foot weight). The foot weight is already
  computed at `fit.cpp:194-200`; eShoe stays as it is.
- **Strand hair.** Give each strand its root's correction through `bindStrands`, in `shapeCorrection` and `collide`. Their
  Laplacian is a no-op on strands (`transfer.cpp:253`), and their searches are unbounded.
- *Severity:* medium each.

**Future improvements, not in this plan (the user, 2026-11-08: flag them and skip them for now):**
- **Contact dents and clothing (finding 36).** A dent written after an item is worn never reaches it, and one written before stays
  frozen. The choice when it is taken up: dents move clothing (re-follow in `replaceCpuTarget`), or clothes leave it to the
  collider. Until then nothing changes.
- **Clip playback (finding 12).** Today, by design (`docs/improvements.md:798`), no collision pass runs while a clip plays, and the
  paused pose's correction rides along. That stays: the pass stays off during playback. The choices when it is taken up:
  - zero the correction while playing, so intersections show;
  - run passes back to back (a full layered pass a frame, unmeasured).

### 1. Worn items follow every joint of the figure. Hard. No wire change. Depends on 0g1.

*Built 2026-11-09 (renderer 68c3cf8), awaiting a look. `PoseRig` keeps a chain for each follower whose item parent follows a figure bone above its leader's parent, and writes it from the chain's local transforms (turn, the pivots they move, per-axis scale; shear isn't carried), again whenever a bone on it moves. In the pose plan a twist bone follows a posable twist bone (G3/G8's, not G9's numbered helpers), so the item's twist helpers turn. Tests `FollowChain.*` (G9 sleeve on G8 within 1e-6 at the hand under shoulder twist, forearm bend and twist; a Skyrim neck past chestUpper; a scaled skipped joint) and `Fit.ATwistBoneFollowsATwistBoneToPose`. No test checks a whole worn G8 item on G9 is unchanged; a chain of one bone is posed as before, which covers it.*

Fixes findings 9, 18 and 22, the worst of the read:
- **Lost twist.** Skyrim, G2 and G9 items on G8/G3 drop the forearm, shoulder and thigh twist. The reader puts it at about 12 cm at
  the ankle for 20° of thigh twist with the knee at 60°. The item's own twist helpers go to the bend bones and never turn.
- **Lost spine and neck.** Every Skyrim item drops chestUpper/spine4 and neck2, about 2-3 cm at the shoulders for a 10° bend.

**World-delta following.** A follower's local transform becomes the product of the figure's local transforms, from just below the
joint its item parent follows down to its own leader: rotation, translation about each pivot, and scale as `apply()` handles it.
It is recomputed when any bone in that chain changes.
- No item nodes are added. Proxy joints were weighed and are more invasive: about 17 files read a rig's bones, and
  `removeFollowers` drops only the rig's own nodes (`pose_rig.cpp:168-184`).
- Copying a world turn alone isn't enough: a skipped joint that bends moves the next pivot (spine4 moves neck2's).

This fixes the Old path. After step 5, layer garments skin to figure bones and don't use it.

**Tests:**
- a G9 sleeve on G8 under 45° shoulder twist ends within 1 mm of the body's forearm;
- a Skyrim bodice under a 10° spine4 bend keeps its neck opening within 1 mm of the body's neck2 pivot;
- an item joint under a scaled figure joint keeps the figure's scale;
- G8 items on G9 (correct today) are unchanged.

**Look at:** Helga on Genesis 9 under a walk, the shoulders and sleeves; a G9 or Skyrim glove on Genesis 8 with the forearm
twisted.

### 2. The skeleton spec. Hard. No wire change. Depends on 0a.

*2a built 2026-11-09 (renderer 7265341, 20b7766), nothing to look at by design:*
- *What's there:* `figure/rig/spec.*` is the joint table: id, parent, side, fallback, aims, limb, a finer region (per finger, toe and breast), Pose-tab group, ragdoll part and landmark kind. `aliases/genesis.cpp` and `aliases/skyrim.cpp` are the name tables. `identify.cpp` holds the family rule and each family's twist placement.
- *Shims:* `parseBone`, `matchBone`, `limbOfBone`, `groupOf`, the fitter's `nextSlots`, the ragdoll's part slots and `generationFromBones` now read the table. `planLeaders` and `fitCenters` reach it through `matchBone`.
- *Gate, met:* `RigSpec.EveryInstalledRigsBonesAnswerAsBefore`, with `FV_RIG_NAMES` naming a corpus collected into the scratchpad (never committed). It covers 1446 installed rigs: 43830 bones, 470 of them Skyrim's from 8 nifs, 9 base figures and 13014 leader plans. None differ, and every spelling of every alias agrees too.
- *Conventions:* written in `spec.hpp` and pinned for all six rotation orders.
- *Open:* the check of one bone with a multi-axis orientation against a DAZ Studio export, which needs DAZ Studio.
- *Kept as before:* a name the table doesn't know still answers by its words, so Skyrim's Calf still groups under Other.
- *Not recorded yet:* rest directions per family (step 3 measures them) and glute regions (no joint has them).

Hard because every pose and wear reads it: one wrong alias silently changes a pose or a fit. So it lands in two parts.

**2a. The table, behind shims.** Lays down `figure/rig/spec.*`, `aliases/*` and `identify.cpp`. Each joint records:
- **Identity:** an id (today's `parseBone` slot names; ids are keyed, names are aliases, as DSON skins bind by id at
  `rig.cpp:182`), side and parent.
- **Aim:** the aim joint (from `nextSlots`) and the fallback joint (from `matchBone`'s chain). Also the rest direction per rig
  family, and whether the joint may be held as a landmark (step 3).
- **Region:** the limb region (from `limbOfBone`), split into left and right breast and glute, one per finger and toe; the physics
  part (from `partSlots`); the Pose-tab group.
- **Twist placement** per rig family: in the chain for G3/G8/G8.1, side helpers for G9 and Skyrim, none for G2 and VaM.

`parseBone`, `matchBone`, `limbOfBone`, `planLeaders`, `fitCenters` and `groupOf` become thin shims over it.

*Gate:* a golden test runs every installed rig's every bone through the old and new answers and finds them byte-identical.

**Pin the conventions:**
- **Rotation order:** write the formula, and check one bone with a multi-axis orientation against a DAZ export.
- **Scale:** along rest-aligned axes (`pose_rig.cpp:619-646`).
- **Translation:** in the parent frame, not turned by `orient` (`:636`).
- **Shape formulas:** only `center_point` changes rig geometry, and `end_point` stays at base. The spec mustn't lean on end points.

**2b. Consumers moved one per commit. Easy each.** These move: retarget, ragdoll, VaM, contact, flesh, procedural layers, shape
sliders, heels, the generation readers (both detectors, `classifyDaz`, the props topic) and the app's mirror and folder readers.
The heel's foot pose moves to rest frames (test: a G8F heel's foot pose on G9 gives the same world foot pitch within 1°).

**Look at:** nothing should change.

*Built 2026-11-09 (renderer db0ac9c, 9794cfc, 657d9af, a62a0aa; protocol 55), awaiting a look. Three of the moves change what
the user sees, so "nothing should change" no longer holds for them:*
- *Readers moved byte for byte (db0ac9c; the library gate still finds 0 of 13014 leader plans differ): retarget's slots, the
  ragdoll's parts (`ragdollPart` from the part column, replacing `partSlots`/`mergedSlots`), VaM's parts, contact's body parts,
  flesh's breast check (the joint's region), the procedural layers' landmarks, the shape sliders' slots, the Skyrim fitter's
  calves check, fv_parity. `classifyDaz` and the props topic's generation already went through `identifyGeneration`, on the spec
  since 2a.*
- *The heel (9794cfc): the angles go over as the same turn at rest, from the item's own skeleton's frame to the figure's, held
  first to the made-on bone's limits. Measured on the library's 109 G8/G3 wearables that pose `lFoot`, worn on G9 (real G8F
  and G9 frames, numbers only): copied, 6.2° median and 9.0° most off the made-on turn, toe pitch up to 4.2° off; now 99 are
  within 1°, the other 10 held back by G9's own foot limits (4.2° at most). The test checks the whole turn within 1°, since in
  the fixture the pitch alone moved only 0.3° while the toe yawed 4°.*
- *The source figure of a pose file (657d9af) is read by `rig::identify`; Genesis 3's heel decides only when nothing else names
  a family (zeroing poses name every generation's bones). Of the library's 14963 pose files, none changes figure, 958 that found
  none now find theirs and so retarget onto another generation (893 G9 hand and foot presets, 40 G3 foot poses, 19 G8.1
  expressions, 6 G8 arm poses), and 2 Genesis 1 hair poses lose theirs. Gate `RigSpec.EveryInstalledPoseFinds…`
  (`FV_POSE_BONES`).*
- *The Pose tab's mirror (a62a0aa) swaps by the pose topic's `mirror`, `rig::counterparts`: as before on G9 and G8 names, and
  Skyrim's and left/right prefixes too.*
- *Not moved: the app's folder readers (`libraryTargets.ts` `figurePart`, `metadata.rs` `figure_folder`). They read the base
  figure's library folders, not bones, and TypeScript and Rust can't call the spec; it would take a generated table for two
  short patterns.*
- *Look at: a G8F heel on a G9 figure (the foot no longer yawed), Pose › Mirror on a G9 and a G8 figure, a G9 hand pose on a G8
  figure (now retargeted rather than skipped).*

### 3. The body map (3a, 3b). Moderate for Genesis types, Hard for Skyrim types. Depends on 2a, 0b, 0g1.

**Measure first.** A script that reports, per region, a garment's clearance on the target minus its clearance on its own source
body. Run it for today's fitter on:
- the 13 G8/G3 garments of `docs/improvements.md:891`, on Polina 9;
- Helga on Genesis 9;
- a G8F dress on Genesis 9.

It prints numbers and saves nothing (rule 7).

*Measured 2026-11-09 with fv_parity's `clearance` step (renderer b8f2817), the change being clearance on the target minus
clearance on the source body, at rest, for skinned cage vertices (a button hung from a node is placed, not fitted, and left out):*
- *14 G8F and G3F garments on Polina 9 (M7UP Top, DG Top, Commando Tactical Vest, Basic Wear Tank Top, Street Girl Top, GG Top,
  Creekside Shirt, SU Sports Top, Kya Top; G3's Basic Wear Top, School Girl Shirt, Summer Star Top, Dark Storm Corset and Pants).
  In the 3 cm band every one comes out a little tighter: median change −0.00 to −0.16 cm. The 5th percentile is −0.1 to
  −1.1 cm, worst at the chest and collar (Creekside chest −1.13, School Girl chest −1.01, Commando collar −0.88). The 95th is up
  to +0.76 (G3 Basic Wear Top's breast). Outside the band, −1.7 to +1.5 cm.*
- *Two G8F dresses on the G9 base (Kaylee Dress, Ruched Occasion Dress II): median −0.06 and −0.04; tails −1.0 and +0.4 (Kaylee's
  chest).*
- *Helga's dress (Skyrim) on G9: the CBBE body it carries is cut to what shows (38 cm wide, 15 to 147 cm high: no arms, head or
  feet), so its sleeves and hanging panels have nothing under them to measure against. Where something is: chest −0.07
  [−1.46, +0.47], upper arm −0.67, and the pelvis −6.48 [−9.8, −1.4], 48 vertices ending 5.2 cm inside G9's body.*
- *What it says. For Genesis types today's fitter already holds the band to about 1 cm; a clone map's gain there is the chest
  and collar tails, and above all the address format step 4 needs. The Skyrim types are where the fitter is off by
  centimetres. A cut carried body (rule 3) is the usual case, not the exception, so 3b has to match it by position first.*

**Lays down** `figure/bodymap/` as "The map" above, in two parts:
- **3a. Clone maps** (Genesis types). *Moderate.*
- **3b. Fitted maps** (CBBE, 3BA, UNP). *Hard.*
  - The source body is an installed body mod's `femalebody_1.nif`, with its hands and feet nifs assembled, or the body an outfit
    carries.
  - Preset residuals and cut subsets are handled by rule 3.

Maps are cached under their key, with their own folder and budget (the bind cache keeps its own 1 GiB).

**Tests:**
- a body mapped onto itself is the identity;
- two boxes of different proportions map corner to corner;
- a TriAx-skinned and a pruned-skeleton body still map;
- a map read back from the cache is the one made;
- a G8F bust mapped onto G9 stays within the 2.4 cm of `docs/improvements.md:891`.

**Gate**, on G8F→G9 (clone) and CBBE→G9 (fit), with the numbers written into this step:
- round-trip error source → reference → source at every vertex that isn't a landmark, as median and p95, separately for armpit,
  crotch, gluteal fold, under-bust, fingers and the rest;
- the share of the reference's mapped regions the inverse covers;
- stretch p95 (the larger singular value of each triangle's map);
- the fold-free share: no inverted triangles.

*Est.* targets: under 5 mm p95 on clone maps, fully fold-free.

**Look at:** nothing yet; step 4 uses it.

*3a built 2026-11-09: renderer 666224f, `figure/bodymap/` (regions, clone) and fv_parity's `bodymap` gate step; then
c9f495b, the per-vertex frames and the cache.*
- *Regions come from each body's own skin, by the spec, with a 25% border band. A face bone takes its parent's region. Outer
  skin is by surface: not eyes, lashes, mouth, teeth, tongue, tear duct or eye reflection. The base cage now records each
  triangle's surface.*
- *Rest pose. The first run without it showed what the plan said it would: the clone reshapes G9 but keeps its stance. G8F
  mapped only 82%: shins, feet and toes found nothing within 5 cm and the thighs landed over 1 cm off; G3's T-posed arms and
  fingers found nothing at all. The reference is now turned into the type's rest part by part (upper arm, forearm, hand, each
  finger, thigh, shin, foot, each toe, by linear skin). A part turns about its joint, found on both bodies alike as the middle
  of the band where its region meets the one above; this matters because G9's file joint centres, moved with the clone's shape,
  turned G8F's forearm a false 20°. Each part is first pointed at the next band as the source's is, then fitted onto the
  source's skin in its region (Horn's turn about the joint, up to 12 rounds), parents first. The turns: G8F thigh 7.5°, shin
  6.2°, foot 4.2°, arms and fingers 0.2-1.7°; G3F upper arm 50.5°, forearm 41.1°, hand 48.3°, legs 0-2.2°.*
- *Gate, round trip source → reference → source in cm (median, p95), every outer vertex (no landmarks are excluded, as the
  table has none yet):*

  | | all | armpit | crotch | gluteal fold | under-bust | fingers | breast |
  |---|---|---|---|---|---|---|---|
  | G8F | 0.030, 0.119 | 0.106, 0.239 | 0.064, 0.136 | 0.086, 0.161 | 0.053, 0.097 | 0.026, 0.071 | 0.049, 0.083 |
  | G8M | 0.032, 0.123 | 0.085, 0.167 | 0.068, 0.126 | 0.080, 0.133 | 0.030, 0.064 | 0.029, 0.087 | 0.035, 0.076 |
  | G3F | 0.035, 0.189 | 0.363, 1.018 | 0.048, 0.162 | 0.074, 0.134 | 0.054, 0.098 | 0.032, 0.553 | 0.047, 0.083 |
  | G2F | 0.030, 0.144 | 0.094, 0.526 | 0.046, 0.102 | 0.048, 0.150 | 0.041, 0.072 | 0.037, 0.152 | 0.042, 0.066 |

  *How far a source vertex lies from where it lands: median 0.3-0.4 mm, p95 2.0-5.2 mm. Mapped 100% each way for all four. Stretch
  p95 1.06-1.16. Fold-free 97.9-99.4%: 98.7-99.8% outside the nails, 77-92% on them. The folds left are the nail plates and the
  finger and toe skin round them, where triangles of a millimetre or two meet a projection that misses by a few tenths. An
  untangling pass (neighbours' middle, projected again) was tried and taken out: 97.5 to 97.9% for a worse stretch.*
- *Against the targets: under 5 mm p95 everywhere on G8F and G8M; G3F's armpit is 1.0 cm and G2F's 5.3 mm, where linear skin
  bends a 45-50° shoulder turn without correctives (the plan's "as the app poses it" would use the figure's JCMs). Not fully
  fold-free, as above. The 2.4 cm bust check: G8F's breast lands 0.6 mm p95, 1.1 mm at most.*
- *Frames (`figure/bodymap/frames.*`). A vertex's frame is its outer skin's normal and a tangent along its region's axis: the
  axis's part across the normal, so it fades at a limb's end and where the pelvis's axis (up) meets the thigh's (down). The
  axis runs joint to joint, from the middle of the region's band with the region above to that of its band with the region
  below (by the spec's aims, else the regions hanging from it), weighted by area; at a limb's end, to its own skin's middle.
  Each map records, per source vertex, the turn from its frame to the unmorphed G9 base's where it lands: the normal's bend,
  then the twist that brings the tangents together, scaled down where either tangent is weak.*
- *The first axes, from each region's own middle by vertex count, twisted the collar 41-102°, and the head and abdomen 13-15°: a
  finer face pulls the middle forward, and G2's upper arm, nearly all border band, fell back to the chest's axis. Joint to
  joint by area, the twist is 1-5° median over the torso and limbs on G8F and G8M (abdomen 3.0°, upper arm 2.8°, thigh 3.7°,
  hand 3.5°); the bend 4-9°, where the bodies' shapes differ (G8F's breast 15.5°). G3F's T-posed upper arm, forearm and hand
  turn 43-47°, about their turns into the rest (41-50°).*
- *Left: the collar twists about 21° median, as the rigs' collar weights differ (G8's reach up the trapezius, G9's out over the
  shoulder, so the bands themselves lie 10° apart); and the nails, over 100° at p95, where the folds are. The twist matters only
  for an offset with a part along the skin, which a projection along the normal (step 4) doesn't have.*
- *Cache (`figure/bodymap/cache.*`). `cloneMap` reads through it. The key: the type's base cage, G9's, the clone-shaped
  reference, and the SHA of `figure/bodymap/*`, the skeleton spec and the closest-point search. It has its own folder (the
  renderer's cache folder's `bodymap/`) and 256 MB budget. A map is 3.5-4.0 MB. Made in 0.42-0.53 s; a new process reads it
  back in 58-120 ms, all but 3-4 ms of it loading the bases the key hashes. The bind cache's key and whole-file write moved to
  `figure/io/cache_folder` for both (its keys are unchanged), and the parsed-file cache writes through it too.*
- *Tests `BodyMap.*`: regions from a skin (border, parent fallback, sides), outer skin by surface, a body onto itself is the
  identity, a sphere onto a 3% larger one of another tessellation, region, facing, outer skin and reach filters, the clone
  files, a bent leg turned into its rest, a tube leg fitted with nothing to aim at, a region's neighbours by the spec, a
  frame's tangent along a capped tube, a frame turn under a known swing; `BodyMapCache.*`: a map read back is the one made, a
  changed input is another map, a file cut short is made again, no folder writes nothing.*

*3b built 2026-11-09, first part (renderer 69808f8): `figure/bodymap/fit.*`, measured where a truth exists.*
- *What is installed decides the first part. The only Skyrim mod is Helga's outfit. Its carried CBBE body is two patches: the
  upper chest and shoulders above the neckline, and the legs from mid-shin up. It has no belly, hips, bust, arms, head or
  feet, and its torso is weighted to Spine2 alone. No body mod (`femalebody_1.nif` with hands and feet) is installed. So the
  main case waits for one: a full type mapped once, and outfits' cut bodies matched to it by position.*
- *The fit, in four moves:*
  - *one scale and shift, from the joint bands a pose moves little: torso, neck, head, the limbs' roots, knees and ankles;*
  - *the limbs into the rest (`intoRest`), which now skips a part the source has under half the skin of (Helga's shoulder
    sliver had turned the arms 82°);*
  - *an embedded deformation of about 500 nodes. Each round solves the nodes' moves in one dense Cholesky the graph's size,
    then fits their turns to their neighbours (Horn). Stiffness falls from 1 to 0.01 over 30 rounds. A node's skin and
    links stay within its regions and those next to them. The limb joints' bands are held softly as landmarks (0.005 of
    the pull);*
  - *each vertex moved along the source's normal onto its skin, the moves spread over the mesh (5 passes).*
- *A cut source ends at its open edges. A pull landing there counts only within 1 cm along the skin. The map back refuses
  it, so what the source lacks stays unmapped.*
- *Truth test: plain G9 fitted onto a Genesis base, its addresses against the clone map's (fv_parity's `bodymap` with
  `"fit"`; cm on the clone's reference):*

  | | median | p95 | within 1 cm | worst region (median) |
  |---|---|---|---|---|
  | G8F | 0.37 | 1.16 | 92% | pelvis 0.87 |
  | G8M | 0.31 | 1.41 | 90% | thigh 0.97 |
  | G3F (T-posed) | 0.44 | 1.33 | 87% | forearm 0.91 |

  *The gate on those fits is near the clone maps': round trip 1.4-1.8 mm p95, stretch p95 1.08-1.10, fold-free 98.5-99.4%
  outside the nails. 1.3-1.6 s each with the loads.*
- *What sets the error is where each rig puts its joint bands. On the clone, G8F's and G9's lie 1.3 cm apart at the knee,
  1.5 at the hip, 1.4 at the shoulder and 1.6-1.8 at the waist and ribs. The elbow is 0.2 and the wrist 0.3. A fit placing
  one onto the other slides the limb by that.*
- *Tried and set aside: landmarks at 0.02 (better arms, worse pelvis); every band in the scale (G3F's T-posed elbows pulled
  the body 16 cm out of line); no knees in it (shins slid 2.7 cm); a softer last stiffness (worse). The last vertex pass
  took the round trip p95 from 2.0 to 1.4 mm and stretch p95 from 1.73 to 1.10.*
- *Helga's carried body:*
  - *99.6% of its vertices mapped; round trip median 0.4 mm, p95 6.7 mm; fold-free 94.8%; 0.54 s.*
  - *What's left is the strip along the neckline's cut, where the reference lies about 1 cm in front (the body is likely
    drawn in under the neckline).*
  - *17% of G9's skin has a place on it; the rest has nothing under it.*
- *Cache: fitted maps under the source cage, G9's, the reference and the fit's options.*
- *Left:*
  - *a body mod installed, then the CBBE→G9 gate proper, cut bodies matched to its map by position, and preset residuals;*
  - *3BA and UNP;*
  - *the along-limb slide where rigs disagree (a girth profile would place knee and hip by shape);*
  - *the ankle as an along-the-length landmark.*
- *Tests `BodyMapFit.*`: a region's neighbours and landmark flags, a cut body's open edges and a projection refusing them,
  the scale and shift found from the bands, a leg laid onto a thicker one with a calf, a cut leg's missing shin left
  unmapped, a fitted map read back from the cache.*

*3b second part, 2026-11-09 (renderer 53b8a29): the CBBE gate. The bodies are the user's downloads
(CBBE 2.0.3 and 3BA 2.48, `femalebody_1` with hands and feet); only their meshes were unpacked, to measure, and nothing
derived from them is kept (rule 7).*
- *The source is `nif::modBody`: the body nif and its hands and feet beside it, welded within 0.01 mm, skeletons merged by
  name, surfaces Body, Hands and Feet, with UVs.*
- *What it took, each change found by measuring:*
  - *Neighbours. `withNeighbours` took only the region a joint aims at (the chest's neck, the hand's middle finger) and,
    for an unsided region, the left side of a sided neighbour. CBBE weights its bust to the chest, with no breast bones,
    so its bust couldn't land on G9's breasts. 935 chest vertices landed over 1 cm off and 2,022 body triangles folded,
    though the fitted G9 lay within 3 mm. Now a region's neighbours are every region hanging from it, on both sides
    for an unsided one: no chest vertex far, 20 triangles folded.*
  - *3BA's bust bones are "L Breast01" to "03", with no "NPC " and no alias, so its bust had no region at all (2,183 of
    its 2,388 round trips over 3 mm). A name "L ..." or "R ..." is now read as Skyrim's, and Breast01-03 are the pectoral.
    The outfit fitter reads names the same way, so a 3BA outfit's bust now follows the pectoral.*
  - *Hands. A Skyrim hand's knuckles lie about 2.5 cm further from the wrist than G9's. Its fingers are longer (the
    thumb 10.1 cm to 8.9) and curled about 30° more at the knuckles. Turned about G9's own knuckles, a finger couldn't
    follow: tips 3 cm apart, fingers landing 1.25 cm median off, 2,700 hand triangles folded. For a fit `intoRest`
    now reshapes. The upper arm, forearm and hand take the source's length from band to band, and each finger from
    its knuckles' band to its tip. The hand, fingers, foot and toes are moved onto the source's (Horn's fit about the
    points' middle), and the hand and fingers are pulled by the source's closest points too.*
  - *Feet. Skyrim's foot is one region, so where the source has no toes, G9's toes are fitted with its foot.*
  - *Both ways. Each source vertex also pulls the reference's closest skin, in the deformation and in the last pass (a
    bigger bust's underside).*
  - *Tried and set aside:*
    - *more rounds of the turn alone: the fingers turned further, the tips came no closer;*
    - *sizing from closest points: a finger's thickness counted as its length, so G8F's fingers came out 14% short
      and CBBE's pinned to the 1.25 limit;*
    - *moving the hand without sizing the arm: G8F's forearm slid 1.1 cm against its clone map;*
    - *sizing the legs by their bands: the knee's 1.3 cm rig gap took G8F's shin from 0.76 to 1.10 cm;*
    - *sizing a foot onto Skyrim's spread toes: 143 to 308 triangles folded;*
    - *at least four graph nodes per region: no gain once the fingers fit.*
  - *A clone map isn't reshaped. Its reference is already the type's shape, and sizing by G2F's wrist band took its
    forearm and hand to the limits. The clone maps are unchanged.*
- *Gate, round trip source → reference → source in cm (median, p95). CBBE's bust is its chest (no breast bones), so it
  has no breast or under-bust class; it is in "rest":*

  | | all | armpit | crotch | gluteal fold | fingers | breast | under-bust | rest |
  |---|---|---|---|---|---|---|---|---|
  | CBBE | 0.023, 0.087 | 0.030, 0.083 | 0.032, 0.081 | 0.045, 0.103 | 0.024, 0.083 | | | 0.023, 0.088 |
  | 3BA | 0.026, 0.132 | 0.026, 0.064 | 0.030, 0.078 | 0.051, 0.119 | 0.024, 0.086 | 0.044, 0.334 | 0.039, 0.081 | 0.022, 0.086 |

  *Every vertex is mapped. G9's skin is covered back 79%, the rest being its head, which a body mod lacks. Stretch p95
  is 1.03. Fold-free is 99.68% on CBBE and 99.64% on 3BA. What folds is mostly the toes between Skyrim's clefts: 146
  of 16,288 foot triangles on CBBE, 82 body triangles on 3BA. 4.0 and 4.8 s each with the loads. Against the targets:
  under 5 mm p95 everywhere, 3BA's bust the worst at 3.3 mm (the right breast worse than the left); not fully
  fold-free.*
- *Truth, plain G9 fitted onto a Genesis base against its clone map (cm: median, p95, within 1 cm): G8F 0.36, 1.18, 92%
  (forearm 0.28, hand 0.30, fingers 0.35-0.48); G8M 0.32, 1.42, 90%; G3F 0.46, 1.28, 89%. That is the first part's or
  better.*
- *Cut bodies (rule 3).*
  - *`matchCut` matches an outfit's carried body to the whole body mod it was cut from by UV. Among UV twins it takes
    the nearest by position; a seam vertex takes the nearest whole vertex next to its neighbours' matches.*
  - *`cutMap` maps the cut body through the whole body's map. A matched vertex takes its match's address and frame
    turn. A reference vertex keeps its place where its triangle's corners are all in the cut.*
  - *Helga's 5,187 vertices all match CBBE's `femalebody_1`, in 23 ms; round trip median 0.4 mm, p95 1.0 mm. Her outfit's
    preset lies 4.9 mm median from `femalebody_1`: under 7 mm round the armpits, up to 4.6 cm on the bust. That is
    the preset residual step 4 carries (rule 3).*
- *Left:*
  - *UNP, as no UNP body is installed;*
  - *Skyrim's toes, whose clefts fold 0.9% of the feet;*
  - *the along-limb slide on the legs, where rigs place the knee and hip differently;*
  - *the ankle as an along-the-length landmark;*
  - *body mods installed through the app's Skyrim install, not unpacked by hand.*
- *Decided by the user 2026-11-09: no body mod. The user won't install a CBBE body. A Skyrim outfit therefore maps
  through the body it carries where that covers, and falls back to today's direct fit elsewhere, including an outfit
  that carries none. The body-mod path stays for whoever has one. Step 4 measures how much of the outfits' cloth lies
  over carried skin (Helga's covers about 17% of G9).*
- *Measured (fv_parity `clearance`, which now reports it): carried skin lies under 9% of Helga's dress (collar 98%, chest
  23%, belly, forearms and hips none), 41% of her boots, 49% of her choker. So the user chose to fix the direct fit
  first (renderer a672b7f, c3dffe0). Cloth over skin the outfit doesn't carry gets no shape correction, and where Genesis
  9 is fuller (waist, pelvis) the dress sank 3-7 cm into the body, past the push-out's 3 cm reach. For cloth, not
  footwear, the push now runs up to 12 rounds and reaches 10 cm. A vertex skipped because its nearest skin lies off to
  one side, that rays agree is inside, leaves by that nearest skin (the crotch strip inside the pelvis). Over Helga's
  four pieces, cloth over 2 cm inside went from about 680 vertices to none over 3 cm (2 over 1 cm), and the hips'
  median from -5.2 to +0.05 cm. Genesis 8 garments on Genesis 9 are unchanged. The dress's fit takes 0.27 s, against
  0.23. Left: the dress sits about 3 mm tighter on Genesis 9 than on its own body (median, against the cage).*
- *fv_parity's `bodymap` step:*
  - *a body mod's nif on disk (`femalebody*`);*
  - *`"whole"`, an outfit's carried body matched to its body mod;*
  - *why a vertex lands far (the reference doesn't reach, or nearer skin was refused);*
  - *where round trips end over 3 mm, by region and height;*
  - *`"points"`, a part's points from both bodies, to look at.*
- *Tests: a region's neighbours (the chest's breasts and collars, the hand's fingers, the pelvis's thighs); a hand turned by
  its thumb; a hand and finger moved and sized onto a longer one, and not when the reference is a clone's; a cut body
  matched by UV and mapped through its whole body; `RigSpec`'s 3BA breast names.*
