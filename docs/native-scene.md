# Native scene: one C++ renderer owns the figure, the real-time preview and RTX

Branch `native-scene` (app) and `fv-native` (renderer, `native/vk_gltf_renderer`). The old
TypeScript/three.js viewer stays as an A/B fallback until cutover (`settings.nativeViewport`, the
toolbar's **Native** button). Updated 2026-10-23.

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
| `tools/fv_parity.cpp` | the parity harness |
| later: `wardrobe/`, `dforce/`, `materials/`, `scene/` (.fvscene, animator) | same-named TS dirs |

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

Commands so far: `settings.apply`, `load`, `pose.set`, `pose.reset`, `pose.eyes`, `morph.set`,
`morph.reset`, `render.mode`, `session.shutdown`, and in `fv_view`: `select`, `camera.view`,
`camera.frame`, `camera.set`, `camera.get`, `camera.goto`, `view.set` (`display`, `grid`, `pick`:
`mesh` or `bone`). Topics: `session`, `jobs`, `notices`, `scene` (the figure, its node hierarchy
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
stops it by `session.shutdown`. At cutover it replaces `rtx.rs`.

## Phases

| Phase | Scope | State |
|---|---|---|
| P0 | Branches, `figure/` library, protocol skeleton, parity harness | done |
| P1 | First light: load G9/Mirel, orbit, pose, Real-time to RTX | done (user-verified: fast) |
| P2 | Morphs, ERC formulas, driver, joint correctives, rebind, scene dials | done in code: host, protocol, Morph panel and unit tests; the user's visual checks remain |
| P3a | Pose presets, eyes, selection, View and Scene panels | done in code; the user's visual checks remain |
| P3b | Gizmo posing through the pose rig, bone picking, the axis widget | done in code; the user's visual checks remain |
| P4 | Material surfaces, lighting/HDRI/sun, raster sun shadow map | |
| P5 | Wardrobe, add-ons, fitting, grafts, followers via aliases | |
| P6 | dForce, glTF/OBJ imports with animation clips and the Anim panel, `.fvscene` (with edit history), GLB export | |
| P7 | Cutover; delete the TS paths, three.js, the Rust `rtx_*` commands | |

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

## Verification

- **Unit tests** (gtest, `vk_gltf_renderer_tests`): ported from the vitest suites as each area
  moves. `test_catmark`, `test_gzip`, `test_fv_protocol`, `test_formulas`, `test_erc`,
  `test_morph_set`, `test_figure_driver`, `test_eyes`, `test_presets` and `test_pose_gizmo` exist. Viewer, sync and
  frame-loop tests are deleted, not ported.
- **Parity harness.** The TS loader stays as the reference until cutover. `test/parity/cases/*.json`
  lists steps: `load`, `morph` (`{name: value}`, then settle), `pose` (`{"bone/kind/axis": value}`,
  then load the correctives and settle), `preset` (a pose preset `.duf`, applied then settled) and
  `dump`. `pnpm parity:ts` runs the TS side under Node
  (with a `FolderSource` and a disk walk standing in for the Rust `findFiles`, so the Morphs folder
  is listed as in the app), `pnpm parity:native` runs `fv_parity.exe`, `pnpm parity:compare` diffs
  positions, normals, skin and bone matrices (about 1e-4 cm for positions) and the weight every
  morph is applied at (1e-5, formula-driven ones included). Real-library cases need `DAZ_LIBRARY`
  (`assets/daz`); a case names what is `pending` until the port covers it. `parity:native` runs
  the Release exe as built: rebuild the `fv_parity` target first, or it compares stale code.
- **Visual checks** are the user's, per phase: P1 orbit and pose feel; P2 body and face dials, a
  character preset, elbow/knee correctives; P3 select, gizmo (a limit holds, correctives follow,
  hip moves), pose preset, axis widget; P4 skin,
  hair, eyes raster vs RTX, sun shadow; P5 wear 5+ items, G8 on G9; P6 save, restart, reopen.

## Risks

| Risk | Mitigation |
|---|---|
| Input latency through MJPEG | lower quality while dragging, render on change, batch input per frame (P1 measured fast) |
| Morph upload cost: each material group is its own primitive with a full vertex copy | sparse uploads now; split vertices per group in `gltf_build` if it shows |
| Morph CPU cost | sparse CSR morph compute pass if deformation passes about 8 ms |
| Wardrobe rebuild cost | append-primitives rebuild mode; measure in P5 |
| Preview skin plainer than the old TSL skin | accept, or add a cheap wrap term in P4 |
| Two-repo drift | fixtures and goldens live in the renderer repo |
