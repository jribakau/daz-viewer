# Native scene: one C++ renderer owns the figure, the real-time preview and RTX

Branch `native-scene` (app) and `fv-native` (renderer, `native/vk_gltf_renderer`). Since the P7
cutover the renderer is the only viewer: the TypeScript/three.js viewer, the web path tracer and the
RTX bridge are deleted. Updated 2026-10-24.

## Why

The figure (DAZ loading, morphs, posing, wardrobe, dForce) lived in TypeScript on three.js objects.
The RTX renderer kept a mirrored copy, fed by a GLB export plus live edit diffs: about 3.1k lines of
TS (`src/lib/rtx`), process plumbing in Rust, about 1k lines of edit handlers in `mcp_scene.cpp`.
Every feature was written twice, which caused bugs (the stale-TLAS posing bug among them).

The plan: port the scene logic to a C++ library inside the renderer, use the renderer's rasterizer
as the real-time preview and its path tracer as RTX, and stream both into the webview. The Svelte
panels stay and talk to the renderer by id.

## Decisions

- Drop the web path tracer and the WebGPU viewer; keep RTX. The browser build is dropped.
- Formats: DAZ `.duf`/`.dsf`, glTF, OBJ. FBX is dropped for now (ufbx later).
- The native renderer owns the camera and input; the webview forwards events.
- The figure logic is a C++ static library (`figure/`, target `fv_figure`) in the renderer repo.

## Architecture

**Figure library** (`native/vk_gltf_renderer/figure/`, no Vulkan, mirrors the TS layout):

| C++ | Replaces (TS) |
|---|---|
| `io/gzip`, `dson/store` (parse cache, URI resolution) | `loaders/dson/parse.ts`, `rows.ts` |
| `dson/` (loader, rig, materials, morphs, listing) | `loaders/dson/*` |
| `subdiv/catmark`, `mesh/` (build, normals) | `subdiv/`, `workers/meshJobs.ts`, `normals.ts` |
| `morph/morph_set` | `morphs/MorphSet.ts` (CPU backend) |
| `pose/` (pose_rig, erc, formulas, figure_driver) | `pose/*` |
| `figure.{hpp,cpp}` (engine: loader + morphs + driver + rig) | the tail of `loaders/dson/figure.ts` |
| `gltf/gltf_build` (scene graph to `tinygltf::Model`) | `rtx/export.ts`, `gltf.ts`, `material.ts` |
| `jobs/pool` | web workers / `rpc.ts` |
| `tools/fv_parity.cpp` | the parity harness (its TS side is deleted; the tool dumps a load for inspection) |
| `materials/` (surface, lobes, lower, hair strands), `dson/materials`, `dson/material_preset` | `materials/*.ts`, `rtx/gltf.ts`, `rtx/hairAnisotropy.ts` |
| later: `wardrobe/`, `dforce/`, `scene/` (.fvscene, animator) | same-named TS dirs |

**Renderer glue** (`src/`): `fv_host` applies figure output to `nvvkgltf::Scene`; `fv_protocol`
and `fv_events` are the HTTP routes and topics; hooks in `frame_stream`, `renderer`, `main`.

**Threads.** The application thread is the only one touching `nvvkgltf::Scene`; it drains a queue in
`FvHost::onUpdate`. A figure is used by one thread at a time. Loads run on a worker; morph files are
read on a thread pool and taken on the owner's thread by `pump()`, so figure objects stay
single-threaded.

**Data flow.** Pose: `PoseRig` (orient, Euler, orient inverse) to `setNodeTRS`, skinned on the GPU.
Morphs: sparse deltas on the drawn vertices, normals re-welded around what moved, sent as sparse
vertex uploads (`queueVertexUpload`); joint-centre moves go through new inverse bind matrices.
Never dense glTF morph targets for DSON.

**Protocol** (loopback HTTP on the FrameStream server, every request needs `?t=<token>`):

| Route | Purpose |
|---|---|
| `POST /cmd` | `{id, cmd, args}` to `{ok, result}` or `{ok, job}` |
| `GET /events` | SSE: per-topic snapshots and RFC 7386 merge patches |
| `POST /input` | pointer, wheel, key events, batched per animation frame |
| `/stream`, `/frame`, `/size`, `/stats` | the MJPEG stream and friends |

Commands so far: `wear`, `wardrobe.remove`, `wardrobe.visible` (P5), `material.set`, `material.reset` (P4b), `settings.apply`, `load`, `pose.set`, `pose.reset`, `pose.eyes`, `morph.set`,
`morph.reset`, `render.mode`, `session.shutdown`, and in `fv_view`: `select`, `camera.view`,
`camera.frame`, `camera.set`, `camera.get`, `camera.goto`, `view.set` (`display`, `grid`, `pick`:
`mesh` or `bone`), `lighting.set` (a merge patch, see P4a), `params.get {names?}` and
`params.set {values}` (any registered renderer parameter, through nvmcp's parameter tools; a
batch is validated before anything applies). Topics: `session`, `jobs`, `notices`, `lighting`, `scene` (the figure, its node hierarchy
and model stats), `selection` (with `bone`, the pose bone id, for a posable bone), `pose/<fig>`
(with `eyes`, and each bone's scene `node`), `morphs/<fig>`, `render`, `camera` (`position`,
`target`, `up`, `focalLength`, at most every 33 ms while it moves). `load` of a pose preset `.duf` applies it to the loaded
figure; other presets are reported in `notices`. `morph.set` is coalesced and applied once per frame.
`morphs/<fig>` is the visible channel list (a snapshot when it changes, value and weight patches
otherwise). A figure's `busy()` line is a `jobs` entry and `takeWarnings()` goes to `notices`.
Stable ids: `fig:1`, `fig:1/bone/<name>`, `fig:1/morph/<id>`, ...

**Textures.** The Rust texture server (BC7 KTX2, warm user cache) stays. The renderer asks it for
cooked paths on pool threads and references them through `KHR_texture_basisu`; without it, source
images are used.

**Shell.** `src-tauri/src/native.rs` starts the renderer headless with `--stream --fvToken`, and
stops it by `session.shutdown`. `renderer.rs` finds the executable and owns the shader cache; the
old `rtx.rs` bridge is deleted.

## Phases

| Phase | Scope | State |
|---|---|---|
| P0 | Branches, `figure/` library, protocol skeleton, parity harness | done |
| P1 | First light: load G9/Mirel, orbit, pose, Real-time to RTX | done (user-verified: fast) |
| P2 | Morphs, ERC formulas, driver, joint correctives, rebind, scene dials | done in code: host, protocol, Morph panel and unit tests; the user's visual checks remain |
| P3a | Pose presets, eyes, selection, View and Scene panels | done in code; the user's visual checks remain |
| P3b | Gizmo posing through the pose rig, bone picking, the axis widget | done in code; the user's visual checks remain |
| P4a | Lighting (studio, HDRI, physical sky, plain colour), a sun that lights both renderers, DAZ environment presets, the raster sun shadow map, a floor or shadow catcher | done in code; the user's visual checks remain |
| P4b | Material surfaces and the Material panel | done in code; the user's visual checks remain |
| P5 | Wardrobe, add-ons, fitting, grafts, followers via aliases | done in code; the user's visual checks remain |
| P6 | dForce, glTF/OBJ imports with animation clips and the Anim panel, `.fvscene` (with edit history), GLB export | done in code; the user's visual checks remain |
| P7 | Cutover; delete the TS paths, three.js, the Rust `rtx_*` commands | done in code; the user's visual checks remain |

### P2 status

**Done (renderer working tree, not committed yet):**

- `morph/morph_set`: channels, lazy channels read on the pool and finished on the owner's thread,
  sparse apply of weight differences, welded normals around what moved, `takeChanges()` as sorted
  vertex lists per mesh (or `all` after a rebuild).
- `pose/formulas` (the push/mult/add/sub/div stack, `spline_tcb`/`spline_linear`), `pose/erc`
  (one graph per figure, interned keys `m:<id>` and `b:<bone>:<prop>/<axis>`, sum then mult stage,
  clamping, memoised evaluation) and `pose/figure_driver` (dials to morph weights, bone channel
  offsets and joint centre offsets; unknown outputs become hidden channels loaded from the url's
  file or the Morphs folder; `captureBaseline()` for scenes that stored moved centres).
- `pose/pose_rig`: formula offsets on top of the posed values, and joint centres that move with the
  shape. The skins are bound again there; `gltf_build` exposes `skinOf` and
  `inverseBindMatrices()` for the host.
- `dson/morphs` (morph files to targets, controllers through linear ERC for worn items),
  `dson/listing` (cached Morphs folder walks), `dson/figure_loader` (`MorphContext`: morphable
  meshes, the main figure's owners, the scene's non-zero dials, `previewCenters`).
- `figure.{hpp,cpp}`: `Figure::load` ties loader, morph set, driver and rig together and applies
  the scene's own dials before returning; `pump()` / `drain()` report `Changes` (bone nodes,
  meshes and their vertices, rebound skins); joint correctives load on the first pose change.
- `jobs/pool`: the process-wide pool behind lazy loads.
- Renderer: `GltfRenderer::setInverseBindMatrices` (marks the skin's render nodes for the TLAS
  refit) and `renderPrimitivesOfMesh` (the targets of `queueVertexUpload`).

**Parity (2026-10-23, `fv_parity` rebuilt from the working tree):** all seven cases match, none
pending. `box-figure`, `g9-duf` and `mirel` now include their scene dials and formulas (3 and 5
non-zero weights on G9 and Mirel). The new `g9-morph-pose` case sets a body shape, a FACS
expression and a neck controller, then bends the left arm, forearm and thigh. After posing it
applies the same 6 weights on both sides, the formula-driven correctives included
(`body_cbs_thigh_*`, `body_cbs_upperarm_z90p_l`, `CTRLMD_N_*`). Native load times are 0.3 to
0.45 s per G9 case (morphs and the posed step included).

**Done since the parity run:** `fv_host` loads through `fv::Figure` and applies `pump()` each frame
(nodes, sparse vertex uploads on every render primitive of the mesh, rebound skins). `pose.set`
goes through the driver, so correctives follow. `morph.set` / `morph.reset` and the `morphs/<fig>`
topic feed `MorphPanel.svelte` on the native path. gtest covers formulas, ERC, the morph set
(incremental flush, sparse `takeChanges`, driver coalescing) and the figure driver. A headless
`--stream` load of Genesis 9 published 1339 channels, and `morph.set` of a body dial came back on
the topic. `test/pose/eyes.test.ts` waits for P3.

**Left:** the user's P2 visual checks (body and face dials, a character preset, elbow and knee
correctives).

### P3a status

- `dson/presets`: `describePreset()` names a `.duf` preset (pose, material, camera, light, render
  settings, ...) and reads a render-settings environment. `Figure::applyPosePreset` applies the last
  key of each animation: `@selection` and hierarchical bone urls, and `#modifier?value` dials.
- `PoseRig::hasEyes` / `aimEyes`: the eyeball rotation channels that turn each eye's rest gaze onto
  a world point, within the bone limits and net of formula offsets. `pose.eyes` aims at the camera.
- `fv_host::load` sniffs presets on the worker; a preset takes no load generation, so it never
  cancels a figure load in flight. The figure's pose topic goes out before `scene`.
- `fv_view`: a click in the stream (down and up under 4 px apart) ray-picks through
  `GltfRenderer::pickAt`; the `selection` topic follows the renderer's selection. Camera views,
  framing, focal length (horizontal 35 mm film), depth of field and display mode (shaded, clay,
  wireframe, normals, grid) map onto renderer setters. The grid now draws in a headless `--stream`.
- Panels: `NativeSceneTree` (stats, hierarchy, click to select), Pose panel "Load pose…" and "Eyes
  on camera", View panel and the 1/3/7, F, Shift+F, G shortcuts routed to the renderer. Navigation
  speeds, the axis gizmo, stats overlay, selection box and focus picking are hidden on the native
  path until the renderer has them; the Anim tab is hidden (no clips on a DSON figure).
- Tests: gtest `test_eyes` (`test/pose/eyes.test.ts` ported) and `test_presets`; parity case
  `g9-pose-preset` (LW G9 Feminine 01 Leg Back) matches. A headless smoke run loaded G9, applied
  the preset (62 bones changed), aimed both eyes, selected the body by a click and framed it in clay.
- A click selects the primitive under the cursor, so the outline covers that surface (the torso
  skin, say); selecting from the Scene panel outlines the whole mesh.

### P3b status

- Renderer: `setGizmoHooks({attach, edit})` hands the transform gizmo's target to the host:
  `attach` gives a node's handles (or none), `edit` gets the dragged local transform instead of
  `setNodeTRS` and the undo stack. `gizmoInput` feeds it pointer events without ImGui;
  `setPickObserver` sees each click pick first; `setShowGizmo`.
- `PoseRig::setLocalTransform` inverts `apply()`: the joint-frame Euler of a local rotation, net of
  formula offsets, clamped. Of the two Euler forms and their turns it takes the one nearest the
  current pose, so a drag past ±90 or ±180 keeps going; a float round trip poses nothing.
  Translation for bones that have it (root, hip). `nearestBone` picks the bone whose segment (joint
  to child joints and end point) is nearest a hit, leaving out the root and everything under the
  head, so a click on the face picks the head. `boneForNode`.
- `fv_host`: the gizmo shows on the main figure's posable bones (rotation, plus move where the bone
  has translation channels). A drag goes to the rig once a frame before `pump()`, so correctives
  follow, and the pose topic is patched. Input is taken before the pump.
- `fv_view`: pointer events go to the gizmo first; what it takes neither orbits nor picks. In bone
  pick mode a click selects the nearest bone and shows the gizmo. The lens is re-applied when the
  renderer's own camera setup (a load) changes the fov, not only on a resize.
- App: the Pose tab switches the renderer to bone picking; the Pose panel selects a bone by its
  name, highlights the selected one, opens its group and scrolls to it. The axis widget shows over
  the native view from the `camera` topic (`quatFromLookAt`), and its axis ends send `camera.view`.
- Tests: gtest `test_pose_gizmo` (round trip through orient and a formula offset, a limit, past
  half a turn, float noise, hip translation, nearest bone); vitest `quatFromLookAt` against three's
  `lookAt`. A headless run on Genesis 9 clicked a 32 x 24 grid in bone mode (head, neck, collars,
  chest, arms, hands, hips, legs and feet picked, no face bones), then dragged a forearm ring: the
  twist channel moved and `camera.get` was unchanged.
- Out of scope: undo of gizmo poses (with `.fvscene` in P6), local-space rings, animation.

### P4a status

**Protocol.** `lighting.set` takes an RFC 7386 merge patch and the `lighting` topic publishes the
same shape (a snapshot, then patches), so a saved topic object replays as a patch:

```json
{
  "env":     {"source": "studio|hdr|sky|plain|none", "path": "", "intensity": 1, "rotation": 0,
              "background": "environment|blurred|color", "blur": 0.35, "color": "#2a2d33",
              "plainColor": "#808080", "skyPreset": 0},
  "sun":     {"enabled": true, "intensity": 2.2, "azimuth": 35, "elevation": 50, "color": "#fff4e6",
              "softness": 3, "shadows": true},
  "shadow":  {"size": 4096, "contactHardening": true, "bias": 1, "normalBias": 1.5},
  "ground":  {"mode": "floor|catcher|off", "height": "auto", "color": "#5a5d62", "roughness": 0.9,
              "darkness": 0.6, "fade": 3},
  "tonemap": {"method": "aces|agx|neutral|filmic", "exposure": 1, "contrast": 1, "saturation": 1,
              "vignette": 0, "temperature": 6500, "tint": 0}
}
```

- The topic adds read-only `env.name`, `env.size` (`[w, h]`) and `env.loading`; a patch may carry
  them and they are ignored. An unknown key, a wrong type or a bad enum value rejects the whole
  patch; numbers are clamped (`shadow.size` to a power of two in 1024..8192). `null` resets a key
  or a section to its default. Shadow biases are in shadow-map texels.
- Units are the panel's. `fv_lighting` converts in one place, ported from `export.ts` and
  `Lighting.ts`: softness to the sun light's `extras.radius` (0.15° of angular diameter per unit),
  three's background blurriness to `hdrBlur` (a fraction of the image's mip chain), ACES exposure
  divided by 0.6, the environment rotation as a quaternion about +Y, azimuth and elevation to the
  direction `(cos el sin az, sin el, cos el cos az)`.

**Renderer.**
- New registered parameters: `rasterShadows`, `shadowLight` (−1: the marked sun, else the sky's
  sun, else the brightest directional light), `shadowMapSize`, `shadowContactHardening`,
  `shadowBias`, `shadowNormalBias`; and for the ground `useInfinitePlane`, `isShadowCatcher`,
  `infinitePlaneDistance`, `infinitePlaneBaseColor`, `infinitePlaneRoughness`,
  `infinitePlaneMetallic`, `shadowCatcherDarkness` and `groundFade` (the fade radius in scene radii).
- `loadHdrEnvironment(EnvImage&&, name)` uploads an image decoded elsewhere, so an 8K HDR decodes on
  a worker instead of stalling the application thread.
- Raster sun shadow map: a depth-only pass before the scene (`shadow_fit.hpp` fits a light-aligned
  box around the scene's bounding sphere, reaching the ground out to its fade radius, snapped to
  whole texels). MASK materials are alpha-tested and BLEND ones hashed, so hair and lashes cast
  cutout shadows. It is bound as a raster-only set 2. Shading uses contact-hardening soft shadows
  (a 16-tap blocker search, then a rotated 32-tap Vogel-disk PCF) whose penumbra comes from the
  same angular size the path tracer samples, so one softness slider matches Real-time and RTX.
- Raster ground: a fullscreen pass after the opaque nodes that intersects each pixel's ray with the
  plane and writes `SV_Depth`. The floor is lit by the environment and the shadowed sun; the catcher
  darkens the background under shadows. Both fade radially, and the path tracer's infinite plane
  gets the same fade (a stochastic hit), so the floor looks alike in both renderers.

**Host.**
- At install a directional `KHR_lights_punctual` light "Sun" (`fvId` `l:sun`) is added to every
  model on a root node carrying the sky-sun marker, so the physical sky follows it. Colour,
  intensity and radius are live light edits and the direction is a node rotation; a disabled sun
  has intensity 0, so turning it on needs no rebuild.
- The studio is a C++ port of `createStudioEnvironment`; an HDR decodes as a `jobs` entry with
  `env.loading` set. A request counter drops a load that finishes after a newer choice, and an image
  that fails to read leaves the previous HDR on screen (or the studio) with a notice.
- A DAZ render-settings preset with an environment loads its HDR from the content library, takes
  its intensity and dome rotation, draws the dome when it says so and turns the sun off, as
  `applyEnvironmentPreset` does.

**App.**
- `src/lib/native/lighting.ts`: `lightingPatch` (Light tab and Render tab state to the patch) and
  `fromTopic` (back). `app.setLighting` / `app.setRaster` send the full state as one patch per
  frame, one request at a time; the topic is copied back (changed values only) when none is
  pending, so presets, clamping and failed loads show in the panels without a slider jumping back.
  The renderer gets the app's state at start-up.
- Light tab on native: "Physical sky" and "Plain colour" sources, a loading hint, and "Cast
  shadows". Render tab on native: Shadows, shadow quality (map size, contact hardening) and a
  Ground selector (floor, shadow catcher, off); ambient occlusion and Temporal AA are hidden.
- The Light tab state (with tone mapping, shadows and ground) is saved as `settings.lighting` and
  restored on both paths. The Rust settings keep it as an untyped field.
- `loadHdri`, the built-in studio and `.hdr`/`.exr` opens go to `lighting.set` on native;
  `NativeViewport` lists the sample HDRIs.

**Tests.** gtest `test_fv_lighting` (sun direction and node rotation, sun radius, `hdrBlur` and ACES
exposure against values from the TS functions, the rotation quaternion, preset rotation, patch
validation, clamping and resets, the studio's key panel at the world direction three shows it) and
`test_shadow_fit` (the box holds the sphere, the far plane reaches the ground at a low sun, small
bound changes move the box in whole texels); vitest `test/native/lighting.test.ts`. A headless run
on Genesis 9 measured the floor block the raster shadow darkens most against the floor above and
below it: 0.77 in Real-time, 0.76 in RTX, 1.00 with shadows off and 0.31 as a catcher. An 8K HDR
`lighting.set` returned in 38 ms and decoded in 1.8 s as a job. A missing HDR fell back with a
notice, the Maui Dome preset applied its HDR, intensity and rotation with the sun off, and
`params.get` / `params.set` read and wrote `shadowMapSize`.

**Out of scope:** materials (P4b), shadows from point and spot lights, DAZ light presets with their
own lights, screen-space ambient occlusion, moving the sun with the gizmo.

### P5 status

**Library** (`figure/wardrobe/`, `figure/figure_wardrobe.cpp`; ports of `Wardrobe.ts`, `follow.ts`, `bind.ts`, `wardrobe/fit/*`):
- `loadDson` with `LoadOptions::attach` loads a wearable into a scene of its own: each top-level node is
  an item, its figure nodes get skeletons bound at the *figure's* joint centres (`fitCenters`, with the
  cross-generation alias), and every mesh is recorded as an `ItemPart` (conforming: skinned to a skeleton
  of its own; geograft pairs; rigidity groups; the library file whose `Morphs` folder holds its own dials).
- `Figure::prepareWear` (any thread; it reads the figure and changes nothing): loads, refits items made
  for another generation (`fitItem`, below), then binds every conforming part to the body's unmorphed cage
  (`bindToSurface`, a uniform grid, in parallel). `Figure::commitWear` (owning thread) merges the scene
  (nodes, meshes, materials, skeletons, with indices moved on), mounts the objects on the figure or on a
  bone, makes the skeleton follow the figure's (`PoseRig::addFollowers` with the alias plan), adds a
  `morph::Follower` per conforming part, hides a geograft's body polygons (`BuiltMesh::hiddenPolys`,
  `mesh::drawnTriangles`), adds the item's own dials ("Loosen Neck") as lazy channels and poses the feet
  for a refitted heel. The same garment again replaces the worn one.
- `MorphSet` followers: a channel that moves the body moves the item through `projectTarget` (the
  bound point's delta, rigidity groups averaged), or through the item's own fitted copy of the morph,
  which loads on the pool and replaces the projection when it arrives.
- `removeItem` takes nodes out of the next glTF (`Node::removed`: indices stay stable, memory is kept
  until the scene is built again), stops the skeleton and morph following and gives the feet back.
- `fitItem` (cross-generation): the skeleton is aliased bone by bone (`matchBone`, `planLeaders`), the rest
  cage goes through a rigid transform per bone (`rigidPlan`), then the shape is corrected toward the
  target body using the source generation's base mesh from the library when it is installed
  (`loadBaseCage`; without it the bone transfer alone), and a vertex just under the skin is pushed out
  (`pushOut`). Footwear takes a foot box instead of the shape correction. A dynamic (dForce) surface is
  not pushed out: dForce drapes it over the body (P6).
- Add-ons: `postLoadAddons` reads the scene's Character Addon Loader list (Genesis 9 eyes, mouth, lashes,
  tear) and the host wears each one, applying its material presets to it before its textures are looked up.

**Host** (`fv_host.cpp`): `wear {rel | path}` (a `load` of a wearable while a figure is loaded does the
same), `wardrobe.remove {item}`, `wardrobe.visible {item, visible}`, topic `wardrobe`. Wears are serial
(a merge grows the scene the next one reads): load and bind on a worker, textures resolved the way the
figure's were (`Loaded::images`), merge on the application thread, then **the renderer's glTF is built
again from the scene graph** (`rebuildScene`, `loadModel`) with the camera put back; one rebuild covers
all of a figure's add-ons. A wardrobe change therefore costs about a load without the file reads; the
Risks table's "append-primitives rebuild mode" is not done.

**App:** the Scene panel lists what is worn (show, take off); library items that are wearables go on the
loaded figure.

**Tests:** gtest `test_wardrobe` (binding, grafts, a body morph reaching a following item and stopping
when it is removed, hidden polygons, bone aliases, twist inheritance, generation ids, the rigid plan).

**Not ported / not verified:** the TS `scene` file edit history for the wardrobe (P6); a material
preset's node chain beyond its last node (the 2026-10-24 fixes route a surface by that node); shape and
property presets (`.duf` morph presets are applied only as pose-preset dials); the base-mesh shape
correction has not been run against real Genesis 8 content here.

### P4b status

**Library** (`figure/materials`, `figure/dson/materials`, `figure/dson/material_preset`):
- `Surface` (what DAZ describes: Iray Uber, PBRSkin, legacy channels, OmniHair colour) is parsed by
  `parseSurface`, a port of `parseDsonSurface`. Textures are library paths. `Material` in the scene
  graph holds the surface, the panel's `Edits`, and the merged `Channels` it came from.
- `lower()` (port of `toGltf`) folds Iray's layers into metallic-roughness plus the `KHR_materials_*`
  and `FV_materials_detail` extensions: one specular lobe and a clearcoat from the dual lobes, skin as
  a volume (or thin scatter), corneas as glass, makeup baked into the base colour, hair
  anisotropy from the strand direction measured on the cards (`hair_strands`), emission against the
  scene exposure. It returns the glTF as JSON with texture *requests* (`TextureRequest`: image,
  `ch=ng|bn|mr`, bump blend, makeup, cutout alpha, the cooker's own vocabulary), and the values the
  panel shows (`Effective`). `toGltf()` resolves the requests into texture infos.
- **Skin is lowered per render mode** (`SkinMode`): the path tracer gets the volume; the rasterizer
  would show transmission as see-through skin, so Real-time gets plain diffuse and specular
  (`render.mode` re-lowers the materials that differ). This replaces the TS raster-only SSS material;
  Real-time skin is plainer, as the Risks table accepted.
- Differences from the TS export: a flat base colour baked under a cutout is not applied a second
  time by `baseColorFactor`; a separate metalness map is not merged into metallic-roughness (the
  cooker has no such op); the real-time-only skin material and `presetSurface` (FBX/OBJ name presets)
  are not ported (P6 brings glTF/OBJ imports).
- Material presets (`.duf` with `#materials/<surface>:?<channel>/value|image_file|image` keys) override
  channels of every surface of that name and parse them again. The preset's node chain is not used
  (one figure per scene); P5 routes it by worn item.

**Host** (`src/fv_materials.*`): `material.set` / `material.reset` edit `Material::edits`, lower the
surface again and write the scene's glTF material in place (`markMaterialDirty`, and the RTX
instance flags when alpha, sidedness or transmission change). An edit that changes a texture (a bump
strength baked into the normal map, a colour baked under makeup) asks the texture server for the
image on a worker (a `jobs` entry) and imports it with `importImageAsTexture` when it arrives; the
material is written then. Topic `materials`: `{figure, items: {"m:<i>": {name, kind, shader, meshes,
textures, values, edited}}}`. Without the cooker (first load of a library whose textures aren't
cooked), a normal map is read from its source with `FV_texture_flip_green`; roughness and height
maps are composed beside cutouts and makeup, and bump blends wait for the cooker (`fallbackTexture`
in `fv_host.cpp`).

**App:** `MaterialPanel.svelte` (the Material tab on the native path): surface list that follows
the selected mesh, colour, roughness, metalness, normal and bump strength, opacity and alpha mode,
double sided, specular, clearcoat, emission; edited values are marked and reset. An edit goes to the
picked surface or to its group (every surface of its kind, so all of the skin at once; for clothing
and props, the surfaces on its meshes), as one `material.set` with a list of materials.

**Tests:** gtest `test_materials` (classification, Iray parse, lobe folding, skin volume vs raster,
cooker requests, edits, cornea, slot resolution, material presets).

**Out of scope here:** per-surface material variants for worn items (P5), saving edits in a scene file
(P6), the TS real-time skin look.

### P6 status

**Scene files.** `scene.state` returns what a scene is made of: how the figure was opened (`source`),
what is worn (library path, visibility), every non-zero morph dial, every posed bone channel that
differs from how it loaded, the material presets opened from the library (`materialPresets`, in order),
the Material panel's edits (`FvMaterials::editState`, keyed by material name or `name#n`) and whether
dForce is on (`dforce`). `scene.restore` waits for the figure's own add-ons (eyes, mouth, lashes, brows:
they go on with the presets the character lists, so the file's entries for them are skipped rather
than worn again bare), wears the other items, then applies dials, pose, material presets, edits and
the dForce toggle, and returns what could not be put back. The app writes and reads these as `.fvscene`
files (`src/lib/native/scene.ts`: `nativeScene`, `applyNativeScene`, plus the camera and render mode);
`actions.ts` `saveScene` / `loadScene` take the native branch when the native scene is on. The edit
history (undo) stays in the app, in the file, as before.

**Imports and animation.** `load` of a `.gltf`, `.glb` or `.obj` goes to `importModel`: the renderer
loads the file (`loadSceneFile`), its materials become the Material panel's (`attachModel`: the edits
are laid straight over the glTF materials, there is no DAZ surface to lower), and the model gets the
same sun and lighting as a figure. Clips play on the renderer's `AnimationControl`; the host publishes
topic `animation` (clips, current, playing, time) and takes `anim.select|play|pause|stop|seek|speed|loop`.
The app's Anim panel (`NativeAnimationPanel.svelte`) shows when clips exist; the Pose panel needs a
skeleton with posable bones.

**Export.** `export.glb` builds the glTF on the application thread (`prepareGlb`), then composes the
textures as the cooker does (normal map green, cutout folded into alpha, rows bottom-up: `composeImage`)
and writes the file on a worker (`finishGlb`), as a "jobs" entry. The file form lowers materials a
little differently from the live one: alpha MASK instead of BLEND, and no `FV_` extensions, so any
viewer reads it. An imported model exports through the renderer's own `save`. Image export sets
`/size`, waits on `render.status` and sets the renderer's `screenshot` parameter.

**dForce** (`figure/dforce/`, `dson/dforce`). A port of the TS settle, split the same way:

- `dson/dforce` reads the simulation settings from the scene: the node's
  `studio/modifier/dynamic_simulation` (type, freeze, visible, influence weights) and one
  `studio/simulation_settings/dynamic_simulation` per material group, merged over the definition
  and under any same-named material channel, then averaged to per-cage-vertex arrays. The loader
  attaches them to `Mesh::dforce`.
- `dforce/solver`: one position-based job holds every dynamic mesh and every collider. Stretch,
  shear and bend constraints, spatial-hash collision with layers as sided constraints (a vertex keeps the
  side it started on), a start-of-job push out of lower layers, substeps from how far the
  colliders move, and a final strength blend. The body is the lowest layer.
- `dforce/skin`: the offset between the simulated and the skinned cage, taken back through the
  inverse of the blend's 3x3, so the drape written as a cage target skins to the simulated shape.
- `dforce/dforce` (`Dforce`): debounced (a pose, dial or wear change restarts the wait), settled on
  the thread pool from a snapshot, applied only if no newer edit arrived, written as the hidden
  channel `dforce:<mesh>` through `MorphSet::replaceCpuTarget` (so the renderer sees it as any morph).
  It skips while a clip plays, and the echo of its own write is not a reason to settle again.

Host: `Loaded::dforce` is made with the figure, off until the wardrobe toggle or a scene file turns
it on (its drape still mangles garments), and poked after every wardrobe rebuild; `onUpdate` pumps
it before the figure's pump, and feeds it the pose and dial changes. Commands `dforce.enable {on}` and
`dforce.resimulate`; topic `dforce` ({figure, enabled, active, busy, draped}). The app's wardrobe list
shows a dForce toggle and a Resimulate button when something worn simulates.

**Tests:** gtest `test_export` (texture composition), `test_dforce` (cloth falling onto a collider and
staying outside it, a pinned surface, a drape skinning back to the simulated shape, the settings parse,
a morph channel's target replaced in place).

**Not verified:** the host code in `src/` (`fv_host.cpp`, `fv_materials.cpp`, `fv_view.cpp`) has been
compiled only against stubs here and read through; nothing has run against a real DAZ library. The
solver's constants are the TS ones, not re-tuned. Not done: an append-primitives rebuild for
the wardrobe, a `fmt=png` option on the Rust texture server (the export composes from the sources
instead), dForce on strand hair (no polygons) and per-item dForce toggles.

### P7 status

**App** (Svelte): the renderer is the only viewport. `Viewport.svelte` (was `NativeViewport`) shows its
stream, forwards input, opens dropped files (Tauri drag-drop) and sizes the frame under the Render
tab's Max resolution. The panels that had a TS and a native version keep the native one under the old
name (`SceneTree`, `MaterialPanel`, `PosePanel`, `AnimationPanel`); `MorphPanel`, `LightingPanel`,
`ViewPanel`, `RenderPanel`, `ExportDialog`, `Toolbar`, `ViewGizmo` and `Library` lost their TS branches.
`actions.ts` asks the renderer for everything: `load` (with `replace` for Shift+click), a second click
on a worn item takes it off (`wardrobe.remove`), scene files through `native/scene.ts`, images through
the `screenshot` parameter, GLB through `export.glb`. Types the panels share moved to `lib/options.ts`;
`scene/sceneFile.ts` is types and `parseScene` only (old files' `nodes` and skin parameters are read
and ignored).

**RTX quality** (`lib/native/rtx.ts`): the old bridge's Render-tab parameters and refine switch, now
over `params.set`: the moving view (DLSS RR at 1 spp, thin skin, fast stream), and after 500 ms of
stillness the refine (accumulation with OptiX, or DLSS with more samples). Any command that changes
the scene or any input wakes it; read-only commands don't. `render.mode` takes `skin: volume | thin`.

**Deleted:** `src/lib/{viewer,loaders,materials,morphs,pose,dforce,wardrobe,subdiv,workers,rtx,anim}`,
the TS-only components, the parity harness and fixtures, `bench/`, the OIDN weights, the three.js,
three-gpu-pathtracer, three-mesh-bvh, oidn-web and upscaler packages and their patch, and the Rust
`rtx.rs` (`rtx_*` commands), `index_textures`, `find_files`, `texture_cache_base` and `gpu_memory`
(with the DXGI dependency). Settings lost `nativeViewport`, the web path tracer's and the texture
budget's fields; old settings files keep them as unknown fields, unused.

**Verified here:** `pnpm check` (0 errors), `pnpm test`, `vite build`, `cargo check` and `cargo test`
on Linux. Not run: the app itself (it needs Windows and the built renderer).

**Review (2026-10-24).** A pass over P4b–P7 with the host compiled against the real headers
(Vulkan 1.4, cpp-httplib, Slang) and the figure tests under googletest. Fixed: two host compile
errors, dForce running at a hundredth of its scale under the metres root, material arrays overrun
while a wear merges, baked textures lost on a wardrobe rebuild, restore and install jobs that never
finished, wears reading joint centres the app thread moves (now a `wearBase()` copy), item dials
left on the mesh after take-off, duplicate dials for an item's copy of a lazy figure morph, the app
reading a replaced figure's topics, frame-size bookkeeping, start/stop races and crash detection,
unordered edits, and scene files for imported models. Left: a drape that lands in the same frame as
a real edit on that mesh hides the edit from dForce's echo check; shutdown can wait on a texture cook
(the cooker's read timeout); imported models get no host sun; removed items stay listed in
`LoadResult::morphs`.

**Not done:** the browser build is gone (the renderer is a desktop process), as the Decisions say;
FBX is not read; per-item SubD levels; the `pnpm rtx:build` script keeps its name.

**Rendering fixes (2026-10-24).**
- *Grid and axes over the figure, grid through the body at a distance:* the overlay compared its own
  wide-range depth with the scene's. It now reprojects each line point with the scene camera
  (`GridPushConstants::sceneViewProj`) and tests grid and axes alike, reading depth with `Load`. The
  rasterizer under DLSS rendered depth only into DLSS's inner buffer; it now blits it up to the G-buffer
  depth (`Dlss::blitInnerToOuter` with a depth aspect).
- *Eyes, lashes and brows missing or grey:* a character's add-on presets are given to every add-on of
  the batch (an "all add-ons" preset sits on one add-on and holds the others' surfaces). A preset surface
  goes under the node its URL names (`presetTargets`), falls back to the surfaces it was split into
  (`Eyelashes` for `Eyelashes Upper`/`Lower`) and to its name without a product prefix (`FE Base` for
  `Base`); surfaces nothing worn has are reported as an info notice. Genesis 9 brows get DAZ's default
  `Card`/`Fiber Eyebrows MAT.duf` (the post-load script DAZ runs is encrypted). Without the texture
  cooker a cutout or makeup is composed into a PNG (`composeImage` with `bottomUp = false`).
- *Left eye edits changing the right eye:* the Material panel re-picked the mesh's first surface on
  every materials patch; it now follows only a change of selected mesh and keeps a pick already on it.
  Left/Right surfaces are labelled as the figure's own side.
- *Pink skin under the physical sky:* the sky was calibrated alone into the HDR range, and its sun came
  on top at about twice that. `SKY_LUMINANCE_CALIBRATION` is now 1/27, matching sky plus sun. The Sun
  panel's strength and on/off scale the sky's sun (`skySunScale`). The default tone map is Khronos
  Neutral (ACES clips red first). RTX volume skin no longer multiplies its base colour by the
  translucency tint: the walk leaves through it, so the tint was applied twice.
- *Strand hair too dark:* the OmniHair colour fit's exponent scale is 0.45 (melanin 0.5 at redness 0.5
  gives the albedo measured for medium brown hair), Diffuse Strength blends the dye in, and ribbon
  hair gets IOR 1.55 at full specular plus 0.4 diffuse transmission in its colour.

Tests: gtest `test_materials` (preset node, split and prefix matching; volume skin base colour; the
hair colour, dye blend and ribbon lowering). Not run: the headless screenshot checks; the fixes were
verified by build, unit tests and `pnpm check` only.

## Verification

- **Unit tests** (gtest, `vk_gltf_renderer_tests`): ported from the vitest suites as each area
  moves. `test_catmark`, `test_gzip`, `test_fv_protocol`, `test_formulas`, `test_erc`,
  `test_morph_set`, `test_figure_driver`, `test_eyes`, `test_presets`, `test_pose_gizmo`,
  `test_fv_lighting`, `test_shadow_fit`, `test_materials`, `test_wardrobe`, `test_export` and `test_dforce` exist. Viewer, sync and
  frame-loop tests are deleted, not ported. The app keeps vitest for its own modules (`test/`: the
  lighting patch, scene file parsing, morph list, virtual grid, library search).
- **Parity harness** (retired at P7). Until the cutover the TS loader was the reference: `pnpm
  parity:ts` dumped positions, normals, skin, bone matrices and morph weights for each case in
  `test/parity/cases`, and `parity:compare` diffed them against `fv_parity.exe`. All seven cases
  matched (P2 status). The TS side, the cases and the scripts are deleted with the TS loader;
  `fv_parity` stays in the renderer for dumping a load.
- **Visual checks** are the user's, per phase: P1 orbit and pose feel; P2 body and face dials, a
  character preset, elbow/knee correctives; P3 select, gizmo (a limit holds, correctives follow,
  hip moves), pose preset, axis widget; P4a sun shadow, softness alike in Real-time and RTX, hair
  shadows, floor and catcher, HDRI rotation, environment presets; P4b skin, hair, eyes raster vs
  RTX; P5 wear 5+ items, G8 on G9; P6 save, restart, reopen, dForce on a dress; P7 the app
  without the Native button: open, drop, Library, export, Render tab RTX settings, shader cache clear.

## Risks

| Risk | Mitigation |
|---|---|
| Input latency through MJPEG | lower quality while dragging, render on change, batch input per frame (P1 measured fast) |
| Morph upload cost: each material group is its own primitive with a full vertex copy | sparse uploads now; split vertices per group in `gltf_build` if it shows |
| Morph CPU cost | sparse CSR morph compute pass if deformation passes about 8 ms |
| Wardrobe rebuild cost | append-primitives rebuild mode (not done; a wear rebuilds the glTF) |
| Preview skin plainer than the old TSL skin | accept, or add a cheap wrap term in P4b |
| Two-repo drift | fixtures and goldens live in the renderer repo; the protocol is listed once, in `fv_host.hpp` |
