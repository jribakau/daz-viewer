# Improvements: open, done, rejected

The backlog for the app since the native-scene cutover: the renderer (`native/vk_gltf_renderer`),
which owns the figure (`figure/`, the `src/fv_*` host), draws the Real-time preview with its
rasterizer and RTX with its path tracer, and streams both into the webview; the Rust shell (texture
cooker and server, library, installer); and the Svelte panels. It lists places where a library, a
built-in feature or a rewrite would beat the current code, and upgrades users would notice; what has
been done and measured; and what was looked at and turned down.

Re-evaluated 2026-10-24, after the cutover. Entries about the deleted three.js viewer, web path
tracer, RTX bridge (`src/lib/rtx`, `rtx.rs`) and `pnpm bench` are gone; the version before is
`git show 350f184:docs/improvements.md`. An entry marked *Checked* was read against the code on that
date; *Not verified* means nobody has seen or measured the effect. Code is referenced by symbol; the
code is the source of truth. The protocol is listed in `fv_host.hpp` and `fv_view.hpp`, the launch
and the RTX switch in `native/README.md`.

The pipeline review of 2026-10-24 read the frame-time, path-tracer and image-quality entries
against the code again; what it added or corrected is marked *Checked 2026-10-24*. The order to do
the work in is [pipeline-roadmap.md](pipeline-roadmap.md). Candidate techniques from reading Unreal
Engine 5.8's renderer against ours (2026-10-25), ranked, are in [unreal-ideas.md](unreal-ideas.md);
one taken up moves here.

There is no benchmark since `bench/` was deleted. The renderer's own headless benchmark
(`benchmarking.cpp`, `HEADLESS_SUMMARY`) times frames; loads, wears and dial drags have no gate.

Effort: **S** = hours, **M** = a day or two, **L** = multi-day.

---

## Open: known issues

Left by the cutover and its 2026-10-24 review. None of the host code has run against a real DAZ
library on the development machine.

- **The scene of props: what the first version leaves out** — 2026-10-24. *Checked* against a
  headless renderer driven over the protocol: four models, two DAZ figures (one dressed, one posed),
  cameras and lights, looking through and orbiting, lock, remove, duplicate, export, a figure's
  state saved and put back. Not yet looked at in the app.
  - *Every composition builds every figure again* — M. `compose()` builds each figure's glTF from
    its scene graph (in parallel), so adding a lamp to a scene of three dressed figures pays three
    `buildGltf`s. A figure whose graph hasn't changed since its last build could reuse it, given a
    revision the figure bumps on every dial, pose, wardrobe, drape and material change (live edits
    reach the GPU as uploads that `loadModel` drops, so the cached glTF must include them).
  - *Cameras, lights and empty props compose too* — S. Adding or removing one reloads the scene,
    where `SceneEditor::addNode` and a light node would do; removing still needs a renumber-free way
    (hide, and leave it out of the next composition).
  - *Undo is the app's* — done 2026-10-24, see the front end entry below. The renderer's own undo
    stack is still cleared on every load and unused by the host.
  - *The gizmo is world space only* — S–M. `TransformHelperVk` has no local space; rotating a turned
    prop about its own axes needs it.
  - *A camera has no frame of its own* — S. It shows the viewport's aspect; a resolution gate (the
    camera's aspect drawn over the stream, and Export using it) would make a camera a shot.
  - *Area lights* — M. The renderer has only punctual lights; an emissive plane prop would do for
    RTX, and the raster view would show it as a glow.
  - *One clip plays at a time* — S–M. `AnimationControl` has one current animation for the whole
    scene, so two animated models can't play together.
  - *Duplicating a figure loads it again* — S–M. It reads the source and restores the state, a few
    seconds for a dressed figure, where copying the `fv::Figure` would be instant. *Looked at 2026-10-26:* not a copy of `fv::Figure`'s members. Its `MorphSet`, `FigureDriver` and `PoseRig` hold closures over the figure's meshes and store (the morph set's mesh lookup, every follower's projection, lazy loaders), and morphs write `BuiltMesh` positions in place, so the meshes have to be cloned and each of those rebuilt against the clones. Needs a dressed figure to verify against; the test library has only the box figure.
  - **Save image** (`screenshot`) took the markers, the gizmo, the grid and the selection outline with
    it: fixed 2026-10-25 (see Done, *The screenshot is the frame without its overlays*).
- **Wearing an item reloads the whole scene** — L, measure first. *Checked 2026-10-24:* `wear`
  ends in `rebuildScene`, which builds the glTF again from the scene graph and hands it to
  `GltfRenderer::loadModel`: new vertex buffers, every BLAS, the TLAS, `AnimationVk`, the materials
  and the RTX pipeline's scene data. File-backed textures are adopted rather than read again (see
  Done). Showing, hiding and taking off no longer rebuild, except for a geograft (see Done).
  - The append merge (`eMergeAppend`) is no shortcut: `SceneGpu::rebuild` destroys every BLAS and
    the animation buffers in every mode, and `recreatePreservingTextures` rebuilds all the geometry.
    It saves only texture work, which adoption already saves.
  - An incremental wear needs new renderer code: vertex buffers and a BLAS for the new primitives
    only, `AnimationVk`'s skin buffers grown, a parse that keeps the existing primitive ids (new
    meshes are appended, as `appendSceneFile` relies on), and a merge of a sub-model whose skins
    use the figure's bone nodes already in the scene as joints.
  - *Measured 2026-10-24* (`samples/nativeTest.fvscene`, the app's log): the rebuild after the
    outfit and strand hair took 1.35 s on the render thread, `buildGltf` 1.1 s of it (the hair's
    strand directions, now measured on the wear's worker, see Done) and `loadModel` 0.25 s. An
    incremental wear would save part of that 0.25 s here, so it waits for a heavier scene.
  - Wears are serial (a merge grows the scene the next one reads); one rebuild covers all of a
    figure's add-ons.
- **A figure loaded on a cold texture cache keeps its source images** — S–M. *Checked:* the load
  asks the cooker for every map with `cached=1`; if even one is not cooked, *every* map falls back to
  its source (`fallbackTexture`: JPEG/PNG decoded by the renderer, mipmaps generated on load, four
  times the memory of BC7), and `cookLater` cooks the set on 4 threads for the *next* load. The
  figure on screen never switches. Keep the cooked maps that were found, and swap each remaining
  one in as its cook lands (`importImageAsTexture`, as `material.set` does for a baked texture).
  Colour maps first: normal maps cook at BC7 `basic`, about 10× slower.
- **Hair shimmers in motion under DLSS** — cause not found. The alpha hash (see Done) holds lashes
  still, and motion vectors cover deforming meshes, but hair cards still shimmer while orbiting.
  Opacity micromaps (below) would remove most of the any-hit noise and are the next thing to try.
- **Not done at the cutover:** FBX (ufbx is the candidate), per-item SubD levels, per-item dForce
  toggles, dForce on strand hair (no polygons), a `fmt=png` option on the texture server (the GLB
  export composes from the sources instead).
- **The front end: what the 2026-10-24 review left open** — *Checked* against the code; the renderer
  side was driven headless, the app was not looked at. Done in the same pass: confirmations for
  Remove (a figure), loading a scene over one and the bulk resets; per-frame batching of the Scene
  inspector, Anim and Vec3 scrubbing; an unsaved mark, a question on closing, a 60 s autosave
  (`autosave.fvscene` beside the settings, `sceneGuard.ts`) offered back after a renderer crash;
  Ctrl+Shift+S into the scene's own file; panels that stay on the last figure or model when a
  camera or light is selected; one shortcut table with a ? list; a Rides on select; an RTX
  Refining/Refined badge; notices at the viewport's bottom right, errors kept until dismissed; the
  Library's search box and source menu in every assets view; a 340 px sidebar minimum and a fluid
  field grid; shared `.seg` and `.chips` styles. In the renderer, `order` composes only when a prop
  moves, and the jobs and notices topics keep their latest entries only.
  - Done after it: undo and redo (`src/lib/undo`, *Not verified* in the app: each step's commands
    are the panels' own, checked by unit tests against a mocked renderer); one `scene.order` as a
    scene file opens (checked headless: one composition for any order); a cancellable image export
    that names its mode; the Add menu's Escape, arrows and outside click; F2 to rename; focus held
    by the Library, Export and the shortcut list; the Pose tab keeps its search, groups and scroll.
  - *R and G are Blender's rotate and grab* — S, a choice to make, not a bug.
---

## Open: frame time and stream latency

Both renderers now reach the user through the frame stream, so these cover the Real-time view too.
From a read-through of the renderer on 2026-10-22, re-checked by symbol on 2026-10-24. No gain is
measured. The shader items need a profiler (Nsight) to rank, so take one capture of an orbiting
figure first.

Estimated by adding up the stages, for the old bridge: at 4K and 60 fps a camera move reached the
webview in about 100–120 ms, against a floor of about 45 ms. Roughly: the readback harvest ~33, the
copy ~4, the encoder queue 0–18, encoding ~18, the next MJPEG boundary ~17, decode and vsync ~18.
Input now arrives on `/input` instead of MCP, so the old ~8 ms MCP wait is replaced by the HTTP hop.

*Measured 2026-10-24* at the stream socket (input POST to the frame's last byte, the browser's
decode and vsync not included; `scripts/pipeline-baseline.py`, [pipeline-roadmap.md](pipeline-roadmap.md)
§0): Real-time 73 ms median on a 4 ms GPU frame, a paused RTX moving view 53–59 ms, a converged RTX
still 50 ms to a frame whose picture changed. (A first measurement of 32 ms from a still counted the
stale re-encode of the unchanged image that a touch's quality drop used to trigger; fixed, see Done.)
*After phase 3 (2026-10-24):* Real-time 41 ms (trials 22–50), RTX moving 56 ms, from a still 54 ms.
*After phase 4 (2026-10-24, `phase4`):* RTX moving 57–69 ms over two runs, from a still 52–65 ms; the
first trial after a long still 260 ms (see the entry below).

### Latency: the view following the mouse

- **A stream-parameter write around a mode switch sends the old picture** — S to find, the frame
  stream's (in flight in another session's encoder rewrite). *Measured 2026-10-25* over fresh 4K
  renderers (the reproductions `repro_first_switch.py` and `repro_raster_race.py` drove them over the
  protocol): `render.mode raster` followed by `params.set {streamQuality 92, streamFullChroma
  false}` makes the stream send the RTX picture again (0.03/255) 60–140 ms after the switch, the
  raster frame about 80 ms after that; the mode alone sends the raster frame first. The same pair
  written while a converged RTX still is shown makes the stream send frames of that picture at the
  refine rate for at least four seconds, from 0.8 s after the write. Not attributed: a quality or
  chroma change re-encoding the last frame ahead of a newer pending one is the first suspect. The app
  sends the pair with the mode only on entering RTX (`rendering()` in `rtx.ts`), where it would show
  the Real-time picture for a frame; *not seen in the app*.

- **The first frame after a long still takes a quarter of a second** — S–M, *not attributed*.
  *Measured 2026-10-24* (`scripts/pipeline-baseline.py`, the first latency trial after a
  converged still and four idle seconds, the later trials after short stills): phase 1 98 ms,
  phase 2 128, phase 3 133, phase 4 262 and 261, against 45–70 ms for the trials after it. Phase 3's
  idle loop and phase 4's hand-off each added to it, so two suspects: the GPU clocking down while
  the loop idles at 10 fps (the first frame then runs at a low clock), and one-off work on the first
  DLSS frame after an accumulation (the DLSS history reset after missed frames, the hand-off's
  cancel, OptiX's guides restarting). Trace one with `LatencyTrace` and the GPU timers of that frame;
  if it is the clock, a frame or two of warm-up on the wake, or a higher idle rate, is the price.
- **Readbacks: the encoder reads the mapped buffer itself** — M. The S half is done (see Done,
  *Readbacks are collected as the GPU finishes them*): the copy is handed over as soon as the frame's
  timeline value is reached. What remains is the 33 MB memcpy under `rawMutex` on the application
  thread (a few ms at 4K, during what would be the pacing sleep when paced, on the critical path when
  GPU-bound). M: the encoder thread waits on the timeline and reads the mapped buffer directly, with
  three or more slots and an "owned by the encoder" flag so the slot is not re-recorded under it.
- **JPEG encoding costs about a frame at 4K** — S to M. `encodeLoop` is one thread running
  `tj3Compress8` from RGBX. Options, cheapest first: a lower `streamQuality` while moving (app side,
  `interactive()` in `lib/native/rtx.ts`, RTX only today); RGB to YUV 4:2:0 on the GPU and
  `tj3CompressFromYUVPlanes8` (the readback drops from 33 to 12 MB); strips encoded in parallel,
  joined with restart markers; nvJPEG through the existing CUDA interop. NVENC into WebCodecs over a
  WebSocket (M) stays an option, but it is 4:2:0 only (keep JPEG 4:4:4 for stills).
- **"Half size while moving" must not go through `/size`** — S. `applyHeadlessResize`
  (nvpro_core2) calls `vkDeviceWaitIdle`, and `PathTracer::onResize` recreates the DLSS feature and
  resets its history, the OptiX targets, the G-buffers and the readback ring. Blit the tonemapped
  image to a half-size image inside `FrameStream` and read that back instead.

### Work done when nothing changes, and stalls

- **An idle view still copies 33 MB ten times a second** — S. Phase 3 slowed the loop to 10 fps
  once nothing has drawn and no request has come in for half a second (see Done, *An idle loop runs
  at 10 fps*); each idle frame still tonemaps, copies and compares the image, as the guard against a
  change that reached the image without a draw or a request (a tonemapper parameter, the helper
  lines). *Measured 2026-10-24:* 5% of a core on a converged RTX still and 8% on a static Real-time
  view, from 16% and 20%. To go further the renderer would expose a counter that moves only when the
  tonemapped image can differ (a draw, a denoise, a tonemapper or display-buffer change, the helpers,
  a resize), and the stream would skip the copy while it stands still and sleep until a request. With
  no client it still copies at 10 fps and encodes frames nobody reads (`copyFrame` doesn't look at
  `clients`).
- **OptiX blocks four times per denoise** — M. `denoiseOneShot` waits on the queue, submits and waits
  for the image-to-buffer copy, syncs the CUDA stream, and submits and waits for the copy back. Its
  buffers are float4 (~530 MB of copies at 4K), and it logs a line every frame. `vk_cuda` already
  has the semaphore helpers to make it asynchronous. Use half4 buffers, and drop the log line.
- **RTX pipelines are created synchronously on first use** — S. *Measured 2026-10-24* on a cold
  pipeline cache: entering RTX created the DLSS pipeline in 2.9 s and the first still created the
  DLSS-off one in 5.7 s, both on the application thread (`createRtxPipeline`, logged as "cache miss,
  deferred=no"); warm, 8–17 ms. The app's cache persists, so it is once per renderer build and
  variant, but the first still after an update freezes the view for 5.7 s. Create both variants at
  start-up, deferred, while the scene loads. *After the merge (2026-10-24):* on the new shaders the
  three creations (raster start, entering RTX, the first still) took 7.9, 8.4 and 7.5 s each, so a
  renderer update now costs about 24 s of frozen views before the cache is warm. The merge also
  brought `logPipelineStatistics` (register and spill counts per stage, in the log): the first
  number to look at in phase 5.
- **Headless builds the whole ImGui UI every frame** — S–M. *Checked:* `renderUI()` runs unless
  benchmarking. Estimated 0.5–3 ms of CPU per frame. First move the state wiring that lives in
  `renderUI` (the selection callback, `m_agentic.tick()`).
  *Checked 2026-10-24:* the early return in `onUIRender` must keep `m_cameraManip->updateAnim()`
  (camera transitions, `camera.frame`) and the `applyPending*` calls before it. Agentic is off in
  our build (`-DUSE_AGENTIC=OFF` in `setup.ps1`). The comment "a headless stream has no UI pass" in
  `selectSceneNodeFromScript` is wrong.
- **Deforming BLASes are only ever refit** — S–M. Built in the load pose and refit after; a pose far
  from it inflates the boxes and slows every later trace. Once a pose settles, or every K refits,
  rebuild them with `PREFER_FAST_TRACE` in the batched refit call (`SceneRtx::updateBottomLevelAS`
  batches since phase 6). *Checked 2026-10-25:* the bone drag's RTX frame is the hair's trace, not
  the refits (AS update 0.8 ms); low until a pose far from the load pose is measured.
- **Editable sessions never compact** — M, mostly memory. `--stream` implies editable, so every BLAS
  gets `ALLOW_UPDATE`, none is compacted, and the full build scratch stays allocated. Choose flags
  per primitive and compact those that don't deform.
- **A dial step's remaining cost is the body's deltas and the host's copies** — S–M. *Measured
  2026-10-25* (phase 6, Mirel dressed, scene camera, a full-body dial at 60 Hz): `setMany` 11 ms a
  step, of which the body mesh's deltas 8 ms (its targets are each under the 16384-vertex parallel
  threshold, so they add serially) and its full weld 3 ms; the formula graph 1 ms; `applyMesh`
  5–6 ms a frame, the copy of every changed mesh's positions and normals into the upload (13 meshes,
  1.7 M vertices). Lower the deltas threshold or add several small targets' deltas side by side (they
  may share vertices, so per-vertex ownership or a merge is needed), and hand `applyMesh` a span the
  renderer copies on its own thread.
- **Every texture staged at once on load** — M. `createTextureImages` stages every image into one
  command buffer; submit in batches of a few hundred MB. It matters most on a cold cache, where the
  sources go in uncompressed (see the known issue above). The decode itself has left the render
  thread (see Done, *A wear's textures decoded on its worker*).
- **Every load generates tangents for the whole scene on the render thread** — M. *Checked
  2026-10-24:* the figure glTF has no TANGENT, so `loadModel` runs `createMissingTangentsForModel`
  over every normal-mapped group of every figure, one serial face loop each, and resizes
  `buffers[0]` once per primitive, which can copy the whole composed buffer. *Measured 2026-10-25*
  (`tangents` in `[fv-time]`): 6–24 ms of a wear's `loadModel`, 9 ms of a figure's; small now.
  Write tangents in `buildGltf`, which runs on a thread per figure; that is also where tangents
  that follow a dial belong (see "Tangents that follow a shape dial").

### GPU cost per frame (path tracer)

- **DLSS Ray Reconstruction at native input is most of a moving frame** — S to try. *Measured
  2026-10-24:* at 4K with `dlssInputSize` 2 (Max, the app's default `rtxDlssInput`; the log says
  "input 3840x2160 for output 3840x2160") a moving frame is 22.1 ms: 13.8 ms of DLSS-RR and 7.8 ms
  of path trace at 1 spp. The upscaler, not the shader, sets the moving frame rate (41 frames a
  second). *Measured 2026-10-24* with input size 1 (Optimal, `--set rtxDlssInput=1` in the baseline
  script; the renderer traces 2560×1440 for the 4K output): the moving frame is 10.8 ms, DLSS-RR
  6.0 and the trace 3.6, so the GPU half of the frame halves. The stream only went from 41 to 48
  frames a second: the renderer's thread is then at 110% of a core and sets the rate (the ImGui
  build, the 33 MB harvest memcpy, the input and the HTTP work, all on that thread). Latency at the
  socket stayed 55 ms. A bone drag went 36 → 50 frames a second, a dial drag 9.6 → 14. The look at
  Optimal is not judged yet: compare by eye in the Render tab (DLSS input size) before changing
  the default. A smaller output while moving ("Half size while moving", above) would cut the RR pass
  further.
- **Every texture is sampled at mip 0, on every bounce** — S. *Checked:* `texGradScale` defaults to
  0 and the app doesn't send it, so each incoherent bounce fetches full-size 4K maps. Keep the camera
  ray sharp for Ray Reconstruction, and use the ray-cone footprint, or a fixed mip bias, from the
  second hit on. *Checked 2026-10-24:* still so; the app doesn't send `ptTexGradScale`. *Measured
  2026-10-24* (`--quick --param ptTexGradScale=1.0`, before the volume-walk change): the moving
  trace 9.2 → 8.6 ms, the still's 19.9 → 18.9 ms a frame, 2.10 → 2.08 s to 64 samples: within
  the run-to-run noise (about 10%). Not sent. A footprint from the second hit on, with the camera
  ray kept sharp, is the version still worth trying; a global bias is not.
- **Opacity micromaps for hair and lashes** — M as an export step in `gltf_build`, L as a GPU baker.
  The renderer reads `EXT_mesh_opacity_micromap` but nothing bakes one, so hair pays the full any-hit
  on every card layer. A 4-state bake from mip 0 × base-colour factor × vertex alpha matches the
  alpha test exactly at texels of 0 and 1; the states are barycentric, so skinning keeps them.
  Likely the biggest hair win, most of all for self-shadow rays. *Not verified:* the refit path with
  micromaps, and hardware support.
- **`ptOptimalShader` is off by default** — S. Iridescence, dispersion, retroreflection, spec-gloss
  and unlit stay compiled in. Turn it on and compare register counts and occupancy. With it on, the
  scene's feature set is in the variant key, so a material edit that adds or removes a feature
  recompiles the path tracer synchronously in headless. *Measured 2026-10-24* (`--quick --param
  ptOptimalShader=true`, before the volume-walk change): the moving trace 9.2 → 9.3 ms, the still's
  19.9 → 18.0 ms a frame, 2.10 → 2.05 s: within the noise, and the recompile on a material edit
  is a real cost in the app. Left off.
- **Too much state is live across `TraceRay`** — M. `PathTracerState` carries the DLSS guide scratch
  through every bounce, though all but `specularHitDist` is final at the first hit; `ePtScatterAsThin`
  is a push-constant flag, so the interactive variant still contains the volume walk. Write the
  guides at the first hit, and make the flag a specialization constant.
- **Punctual lights are picked uniformly** — M. *Checked 2026-10-24:* `sampleLights` picks
  `int(rand * numPunctual)` with a selection pdf of `punctualWeight / numPunctual`; emitters and the
  environment have alias tables. With a key light and dim fills, the fills get as many shadow rays
  as the key. A power-weighted alias table on the host, and the light/environment split by power
  (the fixed 50/50 below).
- **Smaller items:** with the camera moving, `traceSelectionRay` adds a camera ray per pixel every
  frame (reuse the path's first hit); a walk that reaches a back face with the diffuse exit off (the
  refractive exit) runs `processVolumeSegment` twice for the one segment (before the front-face
  test and again before the surface), charging its transmittance twice, *not verified* (the app's
  mode has the diffuse exit on, which clears the medium between the two); `maxPipelineRayRecursionDepth` is 2 where 1 would do; the last
  bounce still runs `bsdfSample`; the light/environment choice is a fixed 50/50 whatever the sun's
  power; `NO_DUPLICATE_ANY_HIT_INVOCATION` is set on all geometry (low confidence that it costs).
- *Checked, fine as is:* staging through `nvvk::FrameUploader`, idle frames upload nothing, the TLAS
  is updated rather than rebuilt; no queue or device waits in the steady-state frame while moving (every accumulate frame waits
  in `denoiseOneShot`, *Checked 2026-10-24*); push
  descriptors; gizmos and grid skipped in headless unless shown; 6–7 dword payloads, one shadow ray
  per bounce, alias-table sampling of emitters and the environment (not of punctual lights, above); Russian roulette from depth 3; a host-cached readback
  buffer; clients share one JPEG and skip to the newest; DLSS makes no extra copies and its feature
  survives `dlssEnable` toggles.

---

## Open: image quality

- **`volume_transmittance.py` fails its lit panel** — S to find out. *Seen 2026-10-25*: "panel lit
  and seen through the medium" gives a ratio of 0.2275 against the expected 0.1409 (±5%), with both
  techniques, on the renderer before the walk-exit fix (the exe of 14:53) and after it, the same
  numbers. Every other check of the script passes. Either the panel's light is attenuated too
  little on one of its segments (camera, shadow) since one of the day's volume commits, or the
  expectation predates one; bisect over the day's renderer commits.
- **The volume walk and the thin preview look alike on Mirel** — S to find out. *Seen 2026-10-24*
  in the app: no visible difference between the volume skin and the surface skin on this figure,
  and the numbers agree (a still with the walk against one with the preview differs by 0.35/255
  pooled). Either the measured medium of this skin is dense enough that the walk's light leaves
  where it entered, which the preview's diffuse lobe already is, or the walk's contribution is
  being lost. Check a backlit ear or nostril, where the walk should glow and the preview cannot,
  and the medium's extinction and albedo the material carries (`makeVolumeMedium`); compare with
  the web path tracer side by side as before.
- **Tangents that follow a shape dial** — M, in the renderer. The renderer generates tangents at
  load (`createMissingTangentsForModel`); skinning and morph targets transform them, but a dial
  arrives as a vertex upload (`VertexUpload`: positions and optional normals), so the tangents stay
  those of the loaded shape. Recompute them for the changed vertices and their triangles from UVs.
  The effect grows with how far the surface turns: big proportion changes, normal-mapped detail,
  hair anisotropy.
  *Checked 2026-10-24:* `VertexUpload` has no tangents and skinning reads the load-time
  `baseTangents`. Their natural home is `buildGltf` (see "Every load generates tangents for the
  whole scene on the render thread").
- **Dual-quaternion skinning, more than four influences** — M–L. The figure keeps the four
  strongest weights (`mesh_build.hpp`, `dforce/skin.hpp`), approximates TriAx weights
  (`dson/rig.cpp`), and the renderer skins linearly. Genesis 8/9 default to blended DQ/linear. One
  renderer now does both views, so the change is one skinning compute shader (`skinning.comp.slang`)
  with a second index/weight pair, plus `nearestBone` and the dForce skin inverse. Fixes the twisting
  collapse at shoulders and forearms.
- **BC5 for normal maps** — M. A little better than BC7 `basic` (2.1° / 28° against 2.8° / 31°), at
  the same size and a fraction of the cook time. BC5 stores two channels, so the rasterizer's and
  the path tracer's normal decode and the GLB export's composition would rebuild z. Before the
  cutover this also meant the three.js node and the web path tracer.

---

## Open: start-up and loading

- **Renderer start-up is the app's start-up** — S to measure. `native.rs` starts the renderer when
  the app opens. With the old bridge one start measured Vulkan context 1.45 s and onAttach 0.7 s
  before any scene; the shader and pipeline caches (see Done) took the Slang compile off a warm
  start. Measure from launch to first streamed frame before changing anything.
- **What a scene's load still costs** — measured 2026-10-24 with
  `figure/tools/cases/native_test.json` (`fv_parity`, no GPU; `samples/nativeTest.fvscene`: Mirel,
  the G9 add-ons, an outfit and strand hair), 4.6 s in all after the fixes in Done (11.9 s before);
  3.1 s after phase 7 (2026-10-25), 2.3 s with the parsed cache warm. The host logs the same phases
  (`[fv-time]`) to `native.log`; the harness's results page shows them per wear. Left, biggest first:
  - **The hair's first parse** — the SAX parse takes 0.8 s for the 76 MB geometry before the cache
    has it (Done); the parsed cache then reads it in 0.13 s. A worn-before item costs the read.
  - Smaller: the hair's `mesh::build` 0.19 s; indexing the G9 morph folder 0.11 s per load
    (`fs::relative` and about ten regexes per file); the hair's `wearBase` hop, 0.1 s of waiting
    for the render thread to finish composing the previous wear (the parse could start before it).
  - Positions are not bit-identical run to run (within 2e-5 cm): morph deltas are summed in an order
    that follows memory addresses.

---

## Open: library, installer, features

- **The installer** — M. No cancel (`extract` blocks on the extractor), progress is one line per
  step (the input count is in it, bytes are not), and no free-space check while nested archives
  stage at two to three times the bundle. A renamed loose archive is a second package, since a
  loose id is the name's hash; a newer version of a DIM package is refused as already installed
  (records keep no version).
- **Archive extraction fallback** — S / L. One extractor is chosen for good (Windows `tar.exe` over
  7-Zip). S: retry with 7-Zip when bsdtar fails (older Windows 10 `tar.exe` builds may not read LZMA
  `.7z`, not verified). L: extract in-process with `zip` + `sevenz-rust2` + `unrar`, for per-entry
  progress; three crates, `unrar` is C++ under its own licence.
- **The texture cache's size and place** — S. `set_cap` is never called (20 GB always), and the cache
  sits under app-local data on the system drive.
- **DAZ Studio instances** — node instances done 2026-10-25 (renderer afdc750). The loader draws the
  target's mesh nodes again under the instance's group, sharing the `fv::Mesh`, and `buildGltf`
  gives them one glTF mesh, so the renderer builds one BLAS for every copy. An instance's transform
  takes the target's place rather than composing with it: only that lines the Stylish Apartment's
  stools up along the kitchen island. "Node and Children" (Instance Mode 0) also draws the target's
  child nodes, leaving out instances among them. A True Dream Home: 542 of 550 drawn, the rest have
  no target in the file. Left: instance groups (`instance_items`, UltraScatter), which no installed
  scene uses yet; `EXT_mesh_gpu_instancing` would suit their thousands of copies.
- **Features that would add the most value:**
  - **Undo / redo** — done 2026-10-24 in the app (`src/lib/undo`): each edit command's inverse is
    read from the topics just before it goes, viewport drags are read across press and release,
    and a removed prop comes back from its scene-file record. Not covered: the Light, View and
    Render tabs, and lighting changes a preset makes.
  - **Cancel** for loads and installs. Loads report `jobs` entries and a replacing load cancels the
    one in flight, but there is no cancel button.
  - **Turntables and image sequences** on the image-export loop (it already sets `/size`, waits for
    `render.status` to settle and saves through `screenshot`), and a convergence bar from the frame
    count instead of "Refining".
  - **Library:** several DAZ content folders; the same product installed as separate G8 and G9
    archives is two products (6 such pairs in 344 packages); an outside DAZ library is still read
    head-only (16 KB per file), so it gets no item-folder links or surface chips; keyboard
    navigation of the grid; a texture pack for a product that isn't installed stays a set of
    whole-set colors (most of the 613 left: Formal Wardrobe, Sunshade Bikini); a piece's outfit
    preset with more than `ITEM_REFS` (12) references loses the folders past it, so a few whole-set
    colors (Creekside) could sit on it.
- **Bounded protocol reads for HDDs** — untested. `protocol::handle` runs on tokio's blocking pool
  (512 threads); fewer parallel reads would need a limit of our own.
- **Verbatim paths sent to the frontend** — edge case. `dunce` keeps the `\\?\` prefix where
  stripping it would break a path, but `assets_dir` and `cached_texture_path` replace `\` with `/`,
  which a verbatim path doesn't allow. Those folders don't hit the cases that keep the prefix.

---

## Open: dForce

- **A held stride still jitters** — S–M. With the contact rules in Done (*Cloth no longer slips into a limb between passes*), a skirt too tight for the stride stays out of both thighs, but about ten vertices caught between a thigh and a fold over it still move 2–4 mm a frame, so the hold runs to `maxHold` instead of coming to rest. Moving the fold's face out instead of pressing the vertex in (tried) made it worse. Not yet run on the real garment: `fv_parity cases/dforce_skirt_striding.json` is the check, with the SITB outfit on Genesis 9.
- **The GPU solver's gaps** — M. The CPU solver's contact rules are not in the kernel (`holdMain` and the passes still drop a vertex at a face's rim, keep one contact per vertex and look at the body before the cloth; `ClothModel::triNext` is there to upload). No self-collision (a second grid over the cloth's own faces), no clearance budgets (every free vertex looks around on every pass), kinematic vertices along straight lines within a frame (upload the bone poses and sweep on the GPU, or more kinematic keyframes a frame), and the settle blocks the application thread (step it one frame per pump, or record into the renderer's frame with a readback ring). A frame over 250 ms is logged with what it saw; `FV_DFORCE_GPU_DEBUG` (1: no recovery, 2: no hold) bisects a kernel. `scripts/dforce-compare.py` measures it against the CPU.
- **Self-collision lets a fold through** — M–L, *measured 2026-10-26* on synthetic cloth (no real garment). The open question was whether a 0.7 cm mesh needs closer passes; it is not the resolution. A ribbon folded in half, its upper half falling 4 cm onto the lower: with cloth contacts looked for every fourth collision pass (today), 505 edges end through the lower half at 1 cm spacing and 84 at 2 cm; looked for every pass, 12 and 0. But every pass makes a crumpled pile (a 60 cm ribbon dropped onto a floor) inflate and float 15–47 cm up, worse with more passes, while every fourth pass leaves it tangled (1,300 crossings at 2 cm, the same before the 2026-10-26 contact changes). A vertex-face push moves the vertex alone and each vertex keeps its own side, so two crossed layers can each be kept "above" the other; and an edge passing through an edge, which tangles a crumple, is never tested. Tried and dropped: reading the side from the last pass, charging a resting vertex's budget with the cloth's motion, a cloth-face depth bound, closer pass spacing. Needed first: edge-edge contacts, and one side per vertex-face pair (or an untangling pass); then look every pass. The case is gtest `Dforce.DISABLED_aFoldFallingOntoItselfStaysOnTop`.

## Open: structure

From the 2026-10-24 review. Each of these removes a class of bugs or maintainer time rather than
frame time.

- **The app still hands two refine modes their still** — S. Since phase 4 the renderer runs the
  default still itself (see Done, *The renderer owns the switch between its views*); `RtxQuality`
  keeps its half-second timer for the viewport's badge (`render.status` polled once a second) and
  for **Refine with: DLSS** (`scatterAsThin 0` for the volume skin under Ray Reconstruction, which
  restarts its accumulation once) and accumulating without the denoiser (`dlssEnable false`, since
  the hand-off needs a denoiser to hand off to). A `still` event from the renderer would replace the
  poll; the two modes could move into the renderer as a hand-off to nothing (a raw accumulation
  shown from the first frame) and a DLSS still that flips the thin flag itself.
- **`fv_host.cpp` is one Impl for everything** — M, no merge cost. About 4,100 lines and one
  `FvHost::Impl` with about 150 members. Seams: the texture-server client (`TextureCalls`,
  `cookedTexture`, `cookLater`, `fallbackTexture`), props and compose, figures and wear (load,
  install, wardrobe, dForce), import and animation, scene files (`exportGlb`, `sceneState`,
  `sceneRestore`), the lighting host, and the pumps and input. A private `fv_host_impl.hpp` and one
  file per seam that registers its own commands, as `FvView` does. After `rtx.set`, so it lands in
  its own file.
---

## Done

Measured on 4 cores unless noted; details are in the commit messages. Only entries whose code is
still in use are kept.

| Item | What changed | Measured |
|---|---|---|
| Three small front-end leftovers | The exposure was saved twice (`Settings.exposure` beside the saved lighting's raster exposure, which overrode it at start-up): it is the lighting's alone now, and a settings file from before the saved lighting moves its exposure in there (`withDefaults`). The viewport re-measures when the display scale changes (`watchDisplayScale`, a media query on the current resolution, armed again for each new one), so a window moved to a monitor of another scale gets a frame of its device pixels. The stream image tries again on an error, 0.5 s then doubling to 5 s, by a counter in its URL (`StreamRetry`), and starts the delays over on a frame or a new renderer | vitest `settings.test.ts` (1 new), `displayScale.test.ts` (3). *Not verified* on two monitors or a dropped stream |
| Undo carries on after a crash | A renderer that died with the scene cleared the history, since the recovered props come back with new ids. Now the stop after such a crash keeps it (`NativeClient.stop`), undo waits while the scene is gone (a step run against an empty renderer would fail and be lost), and opening the autosaved copy aliases each id the file records to its new one (`applyNativeScene`'s `keepHistory`, the stack's aliases); leaving the copy, or nothing autosaved, clears it as before. A worn item's colour step now finds its items by file when it runs, as the other wardrobe steps do (a figure loaded again numbers its items afresh; this was already wrong after undo brought a figure back). The copy can be up to a minute older than the history: a step on a prop the copy lacks fails and is dropped with a notice | vitest `history.test.ts` (3 new). *Not verified* with a real crash in the app |
| Morph favourites and recent dials | The Morphs tab has **All / Favourites / Recent**: a star on each dial keeps it in Favourites, and a dial changed from the panel goes to the front of Recent (the newest 24, `RECENT_MORPHS`). Both are settings (`morphFavorites`, `morphRecent`), by channel name across figures; a figure lists the ones it has. List logic in `src/lib/morphList.ts` | vitest `morphList.test.ts` (4 new), `settings.test.ts` (2) |
| Mirror pose | The Pose tab's **Mirror** swaps the pose's left and right sides in one `pose.set` (one undo step, labelled; two in a row are two steps): `l_`/`r_` (Genesis 9) and `l`/`r` before a capital (Genesis 8 and older) trade values, rotations about Y and Z and a move along X flip, centre bones take the same flips (`src/lib/poseMirror.ts`). The sign convention is DAZ's mirror tools'; *not verified* on a figure in the app | vitest `poseMirror.test.ts` (5), `history.test.ts` (2 new) |
| Strand hair binds along its strands | Every strand point was bound to its closest body point on its own, and a point far from the body widened its search ring by ring until it met it (0.48 s for 300k points on 16 threads). `wardrobe::bindStrands` (used for any mesh with cage polylines, `BuiltMesh::cageLineStart`) binds each root that way, then each later point to the closest body point within `kStrandReach` (3 cm, `figure_wardrobe.cpp`): the same answer as before wherever hair lies on the body. Past it, a point moves with the point above it on its strand, so a strand hanging free follows where it last touched instead of a distant closest point; that is a behaviour change for hair more than 3 cm off the body. Root-only binding, the earlier idea, was not taken: hair lying over the chest or shoulders would stop following the body under it. The search itself (`SurfaceIndex` in `bind.cpp`) is shared with `bindToSurface`, unchanged | gtest `Wardrobe.AStrandBindsAlongItsLengthToTheBodyItLiesOn`, `AStrandWhoseRootIsFarFromTheBodyStillBinds`. Synthetic, 4 cores: 10k strands of 30 points on a 20.8k-triangle body, 0.95 s point by point, 0.49 s along strands (0.20 s with no reach, 0.78 s at 6 cm). Not run on a real hair: `fv_parity cases/native_test.json` logs it as "strand search" |
| Cloth no longer slips into a limb between passes | A skirt too tight for a stride (the open SITB item) left cloth inside the thighs and was recovered every frame, so the hold never settled. Measured on a synthetic stand-in (a tube skirt over two cylinder thighs swung 20–35° apart), four causes, fixed in `figure/dforce/solver.cpp`: a vertex held on a face was let go in a 5% rim along every edge (the "interior" test), so crossing an edge dropped the hold; it is now held while it projects onto the face, and handed to the face it slid onto (`ClothModel::triNext`, `followContact`). The collision pass re-tested a contact with the same rim and cleared it. The body's faces were tested before the cloth's, so a fold pressing a vertex in had the last word; they are tested last now, and a vertex resting on cloth still looks at the body every pass. One contact per vertex swapped between a thigh and a fold over it each pass and held neither; a vertex now keeps a contact on the pose's faces (held every substep) and one on the cloth's | gtest `Dforce.aTightSkirtInAStrideStaysOutOfBothThighs` (fails before: 16 vertices inside, 11 recovered). Stand-in at 3,936 vertices, 20° stride: inside a thigh 300 → 0, recovered a frame 22 → 0, worst stretch 1.45x → 1.22x, the same 4.6 s. Standing, unchanged. The hold still does not come to rest in a stride (see Open). Not run on the real garment |
| Aperture blades | Pick 8 of [unreal-ideas.md](unreal-ideas.md). The RTX aperture was always a disc. A lens now has 0 (round) or 3 to 16 straight blades and a rotation (View tab and camera inspector, Blades under Aperture), sampled exactly: a wedge, then a uniform point in its triangle (renderer 785020e). | Unit tests only (`tests/test_aperture.cpp`): the round case is the old disc, samples stay inside the polygon and fill its inscribed circle in proportion to area (within 0.5%) |
| Bumped normals: terminator and clip | Pick 7 of [unreal-ideas.md](unreal-ideas.md). A normal or detail map's tilted normal gave the diffuse lobe a hard shadow line where the smooth surface was still lit, and a view above the surface that mirrored below the tilted normal had every specular, clearcoat and sheen sample absorbed (black pixels at bumped silhouettes). The diffuse lobe now carries Unreal's shadow-terminator term (also the raster's punctual lights), and the specular lobes clip their normal to the view (renderer 6b6dbdb, nvshaders eeb3366). | Unit tests only (`tests/test_bsdf_lobes.cpp`): sampling matches evaluation on a 35° normal map, a view behind the bump carries over 0.3 where it carried 0 |
| Hair fibre: one offset per hit | Pick 6 (a, c) of [unreal-ideas.md](unreal-ideas.md). A fibre (`FV_materials_hair`, OmniHair ribbons) was evaluated at four fixed offsets in the light sample and again in the BSDF sample. Each hit now draws one offset, shared by both and by the pdf the next hit's MIS reads: a quarter of the shading work per hair vertex. RR's guides on a fibre use its R lobe and longitudinal roughness (renderer b59325b). | Same scene, shader source swapped (the non-DLSS path tracer compiles from `shaders/`, so two exes are no A/B): +7.7% mean on a lit ribbon, +1.3% with the reflecting orders off, 0.1% between repeats; the four offsets missed the edge where Fresnel rises |
| An exposure change keeps the still | Pick 5 of [unreal-ideas.md](unreal-ideas.md), Unreal's `IsExposureDifferentEnough`. The host resent both firefly clamps on every exposure or tone-curve change (ACES divides exposure by 0.6), and both restarted the accumulation: each slider tick cost a hand-off, accumulation and denoises, about 2 s. `ptFireflyClamp` now restarts only an accumulation that reads it, and `ptFireflyClampStill` goes again only once the exposure leaves a 4x band around the one it was sent for (`fv::lighting::stillFireflyClamp`; renderer 5cadff2). | `FvLighting.RendererParamsFollowTheState`; unit tests 459/459 |
| Denoiser guides | Pick 4 of [unreal-ideas.md](unreal-ideas.md). DLSS-RR's guides: linear roughness (was GGX alpha); a specular albedo from `lerp(dielectric F0 · specular, base, metallic)` plus the clearcoat at 0.04 (was a dielectric F0 alone, while DAZ skin's top lobe is the clearcoat); a diffuse albedo `base · (1 − metallic)`; 0.5 for the sky (was 0). Clear glass is seen through by default (`dlssTransparency` Improved; it was off, and the app never sent it) and on the accumulation's frames, so RR, OptiX and OIDN get the iris behind the cornea and eye moisture instead of their white (renderer 1c9f319). | Builds; unit tests 459/459 and 4/4. Checked by eye in the app |
| Performance stats in the viewport again | The web viewer's fps · GPU ms · CPU ms line went with the cutover. View tab → Performance stats now shows, bottom right: mode, frames shown and dropped a second, frame size, triangles; the frame's GPU and CPU ms, the encode, and the input latency (an `/input`'s arrival to the encode of the first frame drawn after it); GPU memory against its budget; and every profiler section with its CPU and GPU ms. The renderer's `/stats` carries the latency and a `profile` (`GltfRenderer::frameProfileJson`, refreshed on the application thread four times a second). | Headless drag on Box.glb: 34 samples, input → frame 45 ms; sections nested to Path Trace (RTX) |
| A rough path meets skin without a random walk | Pick 3 of [unreal-ideas.md](unreal-ideas.md), Unreal's `bSimplifySSS`. After a bounce of path roughness 0.15 or more, a scattering medium hit from outside shades as its thin preview (the diffuse lobes the preview is tuned to match the walk with) instead of starting a walk; skin seen directly or through a mirror or cornea still walks, and a walk's own exit stays volumetric. `ptSimplifyScatter`, default on, not persisted (renderer 1b31b15). | Harness `--quick`, same exe, `ptSimplifyScatter=false` against the default: still trace 49.6 vs 50.7 ms, moving 27.7 vs 26.8 ms, still done 4.05 vs 4.00 s (all noise); still 0.67/255 from the walk, 0.46 between two walk runs. No gain on the full-body figure; untested on a close-up |
| Every BSDF lobe for direct light | Pick 2 of [unreal-ideas.md](unreal-ideas.md). A light sample evaluated one lobe picked at random, as a BSDF sample does: a cornea (transmission 1) picks its transmission 97.5% of the time, which gives nothing for a light on the viewer's side, so a point light's catchlight came in one sample in forty at forty times its value. Next-event estimation now sums every lobe by its weight, and the BSDF sample reports the lobe mixture's pdf so both MIS sides agree (`ptFullLobeEval` 2, the default; 1 punctual lights only; 0 the old single lobe). Four upstream BSDF defects fixed with it, in every mode: retroreflection sampling 2x bright, GGX reflection lit from below its hemisphere, the refraction Jacobian without eta_t², the clearcoat eval in the base normal's frame (nvshaders 59d8b27, renderer fa2f3fe). | `tests/test_bsdf_lobes.cpp` (4/4): the sum is the single lobe's mean, the mixture sample reports the sum's pdf, sampling carries what evaluation integrates to on 8 materials. Checked by eye in the app 2026-10-25 |
| A preset for an item the scene lacks keeps the maps it would remove | `samples/Leyla 9.fvscene`'s brows drew as dark blobs. It wears G9 Eyebrows Card Style 06 and applies Addy Florence Eyebrows Color, a preset made for fiber brows that addresses `G9EyebrowFibers`. With no such node, routing fell back to every `Eyebrows_Primary`/`Eyebrows_Secondary` surface, and the preset's null Cutout Opacity, Normal Map, Glossy and Top Coat Color images cleared the cards' maps: each card drew as a solid 0.7-opacity strip. Through that fallback (`presetTargets` reports `stray`), a preset now sets its values but leaves the maps it would remove; on its own item it still removes them (renderer 258ede7). | `Materials.APresetForAnItemTheSceneLacksKeepsTheMapsItWouldRemove`; unit tests 451/451 |
| The firefly clamp cuts indirect light only | Pick 1 of [unreal-ideas.md](unreal-ideas.md). The clamp scaled a camera sample's whole path by its mean once it passed the threshold, so one bright bounce also cut the direct light of the same path and a tight clamp dulled every catchlight; it also scaled the sample's alpha. Now each contribution is clamped on its own, by its largest channel, and only indirect light: Unreal's path roughness (`PathTracerState::pathRoughness`, a diffuse lobe and a scattering walk counting as 1, entering a walk and reflecting inside it no bounce) above 0.1 before it; a light sample and its BSDF-ray partner are classed alike (`prefixIndirect`). The end of a sample keeps a half-float cap. `ptFireflyClampMode` (1; 0 is the old clamp). Approximate caustics (`ptApproximateCaustics`) is in but **off**: it turned the irises nearly black (their light comes through the cornea, a caustic) | `tests/render/firefly_clamp.py` (new), tight clamp against none: a smooth sphere's highlight 0.002 → 1.000 of unclamped, a front-lit skin slab 0.006 → 1.000 (with the diffuse exit and without), a wall's bounce onto a floor still clamped (0.003). Harness, same tree (`20261025-172817-clamp-base` → `174916-clamp3-default`): the still unchanged (eyes, lips and hair crops +0.00/255 mean; the still clamp at 64/exposure rarely bound), RTX moving and still traces within the noise. With approximate caustics on (`173905-clamp2-new`) the irises lost their colour (eyes −0.75/255 mean, the iris pattern gone). The harness scene puts no catchlight in the eyes; the gain shows in the app's DLSS frames, for your eye |
| A `--quick` harness run takes 1:42, not 6 minutes | Two waits made most of a run. (1) The harness read GPU timers one at a time, 40 frames each, during 4–8 s drives: a timer that did not tick (the raster's `Raster` and `Sorting blend nodes` in a dial drag, DLSS once the orbit had ended) held `vk_gltf_measure` for its 60 s first-sample budget, and the ones read late came from frames after the motion. `vk_gltf_measure` now takes `timers` (renderer `src/mcp_timing.cpp`, `GltfRenderer::measureTimers`): all on the same frames, and one that does not tick is an entry with an error as soon as the others are done; the harness makes one call per drive (`measure_all`; a renderer without the list gets the old loop). (2) The renderer starts in RTX and the harness sent the app's RTX settings only in its RTX section, so the still after the load and after the camera move ran to the renderer's own sample count and the settles waiting on them ran out (30 s each). `enter_rtx` now runs at the start too, as the app has its settings from the start | `--quick`, 4K, scene view: 6:04 (`20261025-163652-bugfix-final`) → 1:42 (`165016-timers-together3`); the Real-time section ~3.5 min → 38 s. The timers now add up: the moving frame 68.5 ms = path trace 53.9 + DLSS 14.3 + tonemap 0.2, where before DLSS was missing and tonemap read 6.8 ms off a still. The moving trace reads 47.7 → 53.9 ms because it now covers the whole orbit rather than its end: **moving-trace numbers from before this change are not comparable**. The bone drag's GPU frame is measured (5.8 ms; it was empty). Still, images and every other measure within the noise |
| A walk's exit divides out its own medium; each walk has its own budget | Found reading Unreal 5.8's path tracer against ours (2026-10-25). The diffuse exit (`ptVolumeDiffuseExit`) divided the exit colour by the albedo of the surface the walk reached, not of the medium it walked in: a walk in the skin that met the back of a lash card or two-sided cloth was divided by the 0.05 floor (an exit twenty times its colour, a bright speck), one leaving the face through the lips by the lips' albedo. The entered material is kept in `PathTracerState::volumeMaterial` and its albedo divided out. `scatterBounces` was never reset, so a path's second walk started with its first's Russian-roulette budget and hard cap partly spent; it starts again on entering a medium | `tests/render/volume_walk_exit.py` (new), a back-lit skin slab: with a white two-sided card inside, 3.04 before (14 times the slab without it, 0.21), 0.19 after; with hidden faces of albedo 0.2 against the front's 0.8, 0.84 before (4 times), 0.210 after (identical). Same-tree A/B, `--quick` (`20261025-163047-bugfix-base` → `163652-bugfix-final`, all four fixes): the moving trace 47.7 → 47.7 ms, the still's 45.8 → 47.3 (within the noise), the still to converged 8.13 → 8.29 s, the still 0.16/255 pooled (worst cell 4.7). The face close-up needs your eye |
| Hair lobe probabilities sum to 1 | `hairOrders` took each lobe's probability as its green channel over the sum of the lobes' luminance, so the four did not sum to 1; `hairSampleDirection` gave lobe 3 the remainder while the density reported `pdf[3]`, which biased coloured (brown, red) hair. Each probability is now its luminance share, and a fibre with no weight at all samples lobe 3 with probability 1 | By construction (the sampler's remainder is `pdf[3]`); no hair render test. In the A/B above. Coloured hair needs your eye |
| Depth of field focuses on a plane, and the lens disc lies in it | `samplePixel` put the focal point at the focal distance along each ray, a sphere: off the axis the plane in focus came short (a 35 mm lens about 13% short in the frame's corners). It is now the plane at that distance along the view axis, which is how autofocus measures it. The aperture disc's axes were read through the transposed view matrix (`mul(viewMatrixI, v)`, upstream's), so on any turned camera the disc was tilted out of the lens plane | `tests/render/depth_of_field_plane.py` (new), an emissive checkerboard square to a wide-angle camera, contrast (σ/mean) of the corners against the centre: 0.21 against 0.78 before, 0.80 against 0.78 after; the same scene turned (yaw 40°, pitch −25°) 0.28 before, 0.78–0.80 after |
| The harness saved an RTX frame as raster.jpg | Four 4K frame-view runs (`20261025-105116-p6-full-frame`, `141316-stream-after`, `143257-still-clamp`, `145627-stream-raster-beforenow`) saved the RTX picture under `raster.jpg`: each matches its own RTX still to 0.10–0.25/255, against 1.9–14 for every other run, and the crops show the path tracer (grainy floor, contact shadows, a matte skirt). It was read first as noise, then as a redraw bug; it was neither. The renderer starts in RTX, the harness switched to Real-time and then set `streamQuality` and `streamFullChroma`, and that pair right after the switch makes the stream send the old RTX picture first and the raster frame a draw later (always, over fresh renderers), sometimes over a second later (the stale runs' idle sample after the save caught it being encoded). Its `wait_quiet` then settled on the re-sent RTX picture. The mode alone sends the raster frame first. The harness now switches as the app does, with the mode alone (`switch_to_raster`), settles on a picture that differs from the one before (`settle_after`, also after `camera.goto` and in `--drags`), and records `rasterFrameStale`; `baseline-gate.py` gates `raster.jpg` only between runs that recorded it false. The measurements of those runs stand (they redraw after the save); `raster-phase3-vs-p6.jpg` in the p6 folder compared an RTX frame. The app is not affected: it leaves RTX with the mode alone | `scratchpad` reproductions over fresh 4K renderers (Fox): mode then the two stream parameters, 8 of 8 sent the RTX picture first (0.03/255 from it) at 61–138 ms and the raster frame at 138–220; the mode alone, 3 of 3 the raster frame first at 47–63 ms. After the fix, three `--quick --view frame` runs (`20261025-152621-raster-settle1`, `154137-…2`, `154827-…3`): `rasterFrameStale` false in each, the three raster frames identical (0.000/255 pooled), 0.001 from the earlier good state and 2.46 from their own RTX still; the gate passes them against each other. The gate now also names Render settings that differ between two runs (these were made after the app's sample cap went 64 → 128 and bounces 20 → 4, which doubled the still's time), and latency counts from 10 ms (12-trial medians of one path spread 39.6–48.6) |
| A frame the GPU memory cannot hold is refused, not fatal | Every allocation that fails ends the renderer (`NVVK_CHECK` exits), nothing read the driver's budget, and nothing bounded the frame: `/size` took 16384², Max resolution lived only in the viewport's sizing, and an export resized to whatever was asked (an 8K export: about 8 GB of per-pixel buffers over the scene). `VK_EXT_memory_budget` is asked for (optional); `GltfRenderer::refuseFrameSize` (from the budget and a per-pixel estimate of the mode's buffers, 48 B raster, 300 B RTX, updated each frame for the stream's thread) refuses a `/size` with 507 and the reason, which `native.resize` throws and the export shows; `render.budget` lets the Export dialog warn before. OptiX's four CUDA-shared buffers read their `VkResult` now and leave the denoiser unavailable instead of importing null memory | Headless: `/size?w=16384&h=16384` → 507 "needs about 80.5 GB more ... 15.5 GB is free", the process alive after; the budget reads 16.0 GB on the 4080 |
| Input events carry their frame and their order | Pointer coordinates went as render pixels with no frame size: the viewport's `scale` changed at once while `/size` waited 150 ms, so clicks in that window mapped to a size the renderer did not have; each animation frame's batch was its own POST to a threaded server, so two could cross (an `up` before the last `move`s); a second button pressed while one was held fired no pointerdown and was never sent. Each event carries `w`, `h` (the size the app mapped to; `scale` now changes when the size goes out) and `seq`; `FvHost::Impl::normalizeInput` scales a batch mapped to another size to the frame drawn, sorts batches, and drops the moves of one that arrived after a later one; the viewport diffs `PointerEvent.buttons` on every move and sends the presses and releases pointerdown and pointerup leave out | Headless: a click at the centre of a 1280×720 mapping picks the Fox on a 640×360 frame; a batch with an earlier number keeps its release (the click still lands) |
| A parameter batch survives a parameter the build lacks | The renderer refuses a `params.set` whole when one name is unknown, so one new parameter left every Render setting unapplied, with only `console.warn` to say so, and settings.json already saved. `RtxQuality.set` drops the parameter the refusal names (`unknown parameter selected for MCP: name`) and sends the rest, telling the user once per name (`RtxHost.warn`, a notice); the Render tab's `applySettings` reports its failures; `send()` checks the HTTP status before parsing | vitest `RtxQuality parameter batches` (2) |
| The port race, and a hung renderer | `free_port` found a port and let it go before the renderer bound it; a renderer that could not bind logged and kept running with no server, and the app waited two minutes for a generic message. The stream ends the run on a failed bind (`app->close()`), `native_start` sees "could not bind" in the log and starts again on another port (twice). A renderer alive but not answering had no watchdog: `render.status` goes every ten seconds with ten to answer, three misses mark it hung (`native.hung`, a notice) and the viewport offers Restart (`native.restart`); nothing restarts on its own | `cargo test startup`; the watchdog and Restart need the app |
| A gate over the harness | `scripts/pipeline-baseline.py` measured and always exited 0. `scripts/baseline-gate.py <run> <baseline>` compares two runs' `results.json` (latency, GPU frame and trace, the still's time, frame rates, idle CPU, load and start times, GPU memory; each with a least change that counts) and the saved frames (the still's and the Real-time frame's pooled 96×54 difference, 0.3/255; the Real-time frame only between runs that checked it, see the row below), and exits 1 on a regression beyond the noise (10%). By hand before a commit that touches the pipeline, against the phase-end run of the same view | Run on `p6-full-frame` against `p6-full` (different views): the view's differences are the failures it names |
| The composed-texture cache knows its sources | The renderer's `%TEMP%\fv-composed` PNGs (a roughness or height map composed without the cooker) were named by `std::hash` of the request's relative path and options: a texture edited in place kept the old composite, two libraries with the same relative path collided, and the hash changes between builds; the write and the rename went unchecked. The name is FNV-1a over the request and each source's path, size and time; a failed write or rename logs and falls back to the source | Builds; not exercised (the app's loads go through the cooker) |
| An image export waits for the still | `exportNativeImage` (actions.ts) took three polls of `refining == false` as settled, and `isRefiningStill()` is false whenever DLSS draws: during the hand-off's delay after the resize and for the whole of **Refine with: DLSS**, so the export could save the moving view. It now awaits the `/size` request (`native.resize` resolves or throws the refusal), then `waitForStill` (rtx.ts): the status until the frame has the size (`render.status` carries `width` and `height`, protocol 7; a renderer without them gets the old fixed wait), then until `stillDone` (converged, or under DLSS the sample cap, the rule the badge uses). The cap saves with a notice that the image did not finish; the size is put back only when nothing else set one meanwhile | vitest `stillDone` (3), `waitForStill` (4). Headless: the size lands in `render.status` 0.18 s after `/size`. *Not seen in the app* |
| One charge per volume segment | `processVolumeSegment` ran before the front-face escape test (`gltf_pathtrace.slang`, the fork's call) and again before shading (upstream's, kept by the merge) with the same distance, and nothing marked the segment paid: every absorbing medium (glass from a GLB) paid Beer's law twice, a scatter walk with the diffuse exit off squared its `T/pdf` at the exit, and the shadow catcher paid a third time. The app's skin was spared only by `ptVolumeDiffuseExit`. The second and third calls are gone | `--quick --view frame --param ptFireflyClampStill=0` (`20261025-143048-volume-once`) against `p6-full-frame`: the still within 0.03/255 pooled (worst cell 1.0), the moving trace 9.6 → 8.6 ms and the still's 11.3 → 10.4 (within the noise), 64 samples in 1.51 s. A glass model needs your eye: it is lighter now |
| The still has its own firefly clamp, and no NaN | The clamp scaled every camera sample's path radiance to 16/exposure before accumulation, so a converged still was biased dark wherever rare bright paths carry the light (the sun in a rough glossy reflection, a caustic, the iris through the eye's moisture). `ptFireflyClampStill` (push constant `fireflyClampStill`, renderer parameter) applies to the frames that accumulate a still; the host sends four times the moving clamp (`kFireflyClampStill`, fv_lighting.cpp). A non-finite sample (which the clamp passed, and which stuck in that pixel for the rest of the still) is dropped | `20261025-143257-still-clamp` against the run with the old clamp: the still within 0.011/255 pooled, 179 pixels brighter by over 8 against 187 darker, so on this figure and lighting the looser clamp changes nothing the eye could see (`still-oldclamp-vs-stillclamp.jpg` in the run's folder); the trace unchanged. A scene with the sun in a rough glossy reflection would show it |
| The screenshot is the frame without its overlays | The selection silhouette, the grid, the gizmo and the helper lines are drawn into the tonemapped image, which `screenshot` saved. The parameter now marks the next frame, which is drawn without them and saved once submitted (`GltfRenderer::onPostRender`, as `--outputSamples` does); the stream shows that one frame bare | Headless: the stream's frame of the Fox has the gizmo and grid, the screenshot has neither (74.8k against 80.5k edge pixels, mean difference 3.8/255) |
| A timed-out command is dropped, and shutdown waits for nobody | `onApp` (fv_host.cpp) reported "timed out" after 30 s and left the task queued: it ran later, its exception lost, and a retry of `scene.clear`, `prop.add` or `scene.restore` applied twice. A task not started in time is now dropped (the answer says so); one running is waited for. `FrameStream::onDetach` joined its HTTP threads while a `/cmd` blocked in `onApp` only woke when `FvHost` detached after it: the stream now calls the protocol's stop hook first (`FrameStreamCreateInfo::stopping`, `FvProtocol::stop`, `Impl::stopAccepting`), and the encoder's wake is sent under its mutex so it cannot be lost | Headless: `session.shutdown` with an event stream open exits in 0.3-1.3 s. gtest 431 |
| Cloth on any worn item | `wardrobe.cloth {item, on, strength}` (`Figure::setItemCloth`, `clothSettings` in figure.hpp): a mesh whose file has no dForce settings gets `dson::defaultDforce` over the cage's polygon loops (`BuiltMesh::cagePolyStart/Verts`, kept by `mesh::build` now), a file's dynamic surface can be held (`freeze`) so it collides as it conforms, and a strength scales the weights; the Wardrobe row's Cloth switch and slider, the topic's `cloth: {able, native, on, strength}`, the scene file's `worn[].cloth`, undo. The strength law changed with it: the tether's compliance goes with `(s / (1 - s))^2`, so a garment set to 0.7-0.9 throughout (the Kai Dress: 0.7-0.88 on every surface) drapes freely while a band painted at 0.2 keeps to a millimetre; with the linear law the dress hung on a 2-7 cm leash and read as stiff | gtest `Dforce.anItemWithoutSimulationSettingsCanBeMadeCloth`; `fv_parity cases/dforce_cloth.json` (bra and belt made cloth, shirt held) and `cases/dforce_dress.json` (the Kai Dress: hem down 20 cm standing, 1 vertex inside the body in a stride; 8.6 s / 14 s on 4 cores for 42k vertices) |
| dForce on a real garment | The first real skirt (M8 SITB on Genesis 9) tore into spikes: DAZ's `influence_weights` map is sparse and an unlisted vertex is 0 (follows the skin), but `figure/dson/dforce.cpp` filled them with 1, so the waistband was free cloth; a partial strength was blended once after the solve, tearing the band's gradient into strips. Now a partial strength is an XPBD tether to the skinned position solved every substep (`kAttachSag`), five extra sweeps per substep over the stretch edges alone converge the hanging rows (`SettleOptions::stretchSweeps`), the sweep between poses is a screw about each bone's joint (not a slerp about the mesh origin), a free vertex lost behind the nearest face of a lower layer is put back every frame (`recoverLost`) and a resting vertex is held on its face every substep (`holdContacts`), and worn items without a simulation modifier are colliders (`Dforce::collidesWith`, the host's clothing). Measured with `fv_parity`'s new `{"dforce": label}` step and `cases/dforce_skirt*.json` (per drape: pinned/soft/free, stretch ratios, body depth, hem; OBJ and sidecar dumps) | Standing: skirt stretch max 1.36x, p99 1.07, no vertex inside the body, hem 2 cm (was 2.1x, 4.8 cm of stretch read as drape); shirt 1.20x / 1.07. Settle 3.3 s for shirt + skirt + belt + bra on 4 cores (was 1.6 s on a broken drape). gtest `Dforce.*` 17, `Collider.*` 4 (listed in the test build for the first time), the suite 421 |
| Live mode holds the pose it reached | A live step was `frame(0, 1)` every frame: after the settle that set the colliders and the pinned cloth out from the pose they memorized (the rest pose) again each frame and swept them to the target through the cloth, which stayed in motion for good (the shirt crumpled, the skirt thrashed, 4-16 cm a frame) and, on the GPU, left the swept faces across dozens of grid cells (1.5 s a frame, then the device lost to Windows' two-second reset). Invisible in the A-pose, where the memorized pose is the target. `ClothBackend::step` now sweeps only after a `setTarget` and otherwise holds at 1, as the settle's hold frames do; both solvers | gtest `Dforce.aLiveStepAfterASettleHoldsThePoseItReached` (13.6 cm moved on the first held frame before, under 0.1 after). `scripts/dforce-compare.py` in the long stride: CPU live vs settle 0.03 cm mean on the shirt, 0.2 on the skirt; GPU vs settle 0.13 on the shirt and 2.3 on the skirt, the difference in the pinch between the thighs (the open item: the GPU has no clearance budgets and lets the back hem ride 10 cm higher); no frame over 250 ms |
| dForce GPU solver, brought up | Compiled and run first time; made to match the CPU solver: the tethers (`attachMain`), the stretch edges coloured first so the stretch sweeps are their colours, the start separated from the body, a sweep after each collision pass, the end blend gone, a colour cap and buffer failures that fall back to the CPU, lost cloth put back at a frame's start and a resting vertex held on its face every substep (`recoverMain`, `holdMain`, a contact per vertex), `[fv-time] dforceGpuSettle`. A collision pass bounds the cells it walks to the vertex's own neighbourhood once it moved further than the depth a pass recovers (the walk grew with the cube of the move), a position that is not a number drops the frame and stops the simulation, a frame over 250 ms is logged with what it saw, `FV_DFORCE_GPU_DEBUG` bisects a kernel. `FV_DFORCE_GPU` is on in `pnpm renderer:build`; the `session` topic's `features.dforceGpu` tells the app whether to offer the mode, and a scene saved with it restores as live on a build without it instead of hanging the restore | `scripts/dforce-compare.py` (headless renderer, every pair of modes, GLB exports compared): SITB outfit in the A-pose, settle vs GPU 0.11 cm mean / 1.1 max on the skirt (1 vertex over 1 cm), 0.17 / 1.4 on the shirt; 16 ms a frame on the GPU (RTX 4080) against ~40 on the CPU |
| Wardrobe collision in layers | Items are ordered by their clearance from the body at rest (`restClearance`, the order worn for a tie) and each is pushed out of the body and of every item already pushed under it, so a shirt clears the bra it was fighting over on the chest (both on the same 2.5 mm shell before) | `Collider.layersItemsInsideOutByTheirClearanceFromTheBody`: the outer garment ends 1-6 mm above the inner in either mesh order. *Not seen in the app yet* |
| Fitting: collision with the posed body, limb-to-limb binding, footwear push-out | Clothing (and any item whose file carries DAZ's smoothing modifier, whose collision and smoothing iterations are read: `figure/dson/modifiers.cpp`) is kept out of the posed body by `figure/wardrobe/collider.cpp`: once the pose or a dial pauses, each item is bound to the closest body point in pose space, pushed out along the skin's normal to a 2.5 mm clearance, the push smoothed over the garment, and the result written as a hidden `collide:<mesh>` morph (dForce's `drapeDelta`, so it skins with the item); dForce-draped meshes are left to the simulation. On by default, `wardrobe.collision` turns it off per figure and the scene file keeps it. The wear-time binding now binds limb to limb (`limbFilter`), so a morph on one leg no longer drags the other leg's cloth, and footwear is pushed out of the foot at fit time like other items (the sole stays: `pushOut`'s sideways rule leaves what lies off the foot's faces) | gtest `Collider.*` (3): a garment half a centimetre inside a body ends 1-6 mm above it, clears when turned off, a simulated or collision-off mesh is left alone; the smoothing modifier's instance channels win over its definition's. The figure suites pass (100). Not seen on a real garment: the pass's cost on a 20k-vertex garment (one `bindToSurface` per collision iteration, on the pool) and its look at a bent elbow are the first things to check in the app |
| dForce GPU solver, a draft | `src/fv_dforce_gpu.{hpp,cpp}` and `shaders/dforce_cloth.comp.slang` behind `FV_DFORCE_GPU` (off): `ClothModel` as buffers, kernels for integrate, one colour of edges (a greedy colouring on the host), collision against the body's grid (built on the host over the frame's sweep, as the CPU solver does) and velocities; a frame is one command buffer submitted and waited on from the application thread, positions read back; the driver steps such a backend in `pump()` itself. Not in it: self-collision, clearance budgets, contact caches, pipelining into the renderer's frame | **Not compiled, not run**: written without a GPU or the Vulkan SDK. Bring-up is the next step (see Open) |
| dForce live mode | `dforce.mode {settle, live}` (protocol 5, the Wardrobe list's mode select, undo, the scene file's `dforceMode`). In live mode the driver keeps one `ClothSim`: it settles once when built, then every frame reads the figure's bones (`currentSkin`, the same matrices the GPU skins with), gives them to the simulation as the next target (`ClothSim::setTarget`, a sweep from the pose it reached), steps once on the pool and writes the drape the frame after through the pose that step was given. A standing pose with the cloth at rest steps no more; a changed mesh (a dial) or a wear rebuilds after the 400 ms debounce; bones never rebuild. The edge sweep runs in parallel over blocks of the vertex range with the few crossing edges after (`partitionEdges`), which also halves the settle | gtest `Dforce.aLiveSimulationFollowsATargetThatMovesEveryFrame`, `Dforce.liveModeDrapesThenStepsOnlyWhileSomethingMoves`. Synthetic, 4 cores: an 11k-vertex skirt steps in 33 ms a frame (settle 6.4 → 3.1 s), a 1.5k one in 9 ms. Not seen in the app: the per-frame cost of the drape's refinement onto a subdivided garment and the vertex upload is the dial path's, measured at 15 ms a frame for the whole figure |
| The dForce solver holds cloth together | The settle (`figure/dforce/solver.cpp`, a rewrite of the port) could not hold cloth: its stretch compliance was soft by three orders of magnitude and one 1/30 s step with four sweeps let gravity win even at zero compliance, so every garment sagged into a rubber sheet. Now each frame is cut into substeps with one sweep each (Macklin's small steps), masses come from density and area so the stiffness numbers are compliances in physical units, bend struts cross polygon edges instead of doubling the quad diagonal, colliders and pinned vertices sweep along their bones (the driver hands the solver its skin) instead of along chords, and the pose is held until the cloth is still. Collisions: the side a vertex is on is read from its last collision pass (the per-substep read let it tunnel), a contact absorbs the motion along the normal (the push read as a bounce), passes are spaced by the depth a vertex can still be pushed back from, the grid is a flat hash with the body's faces swept once a frame and the cloth's faces rebuilt on the passes that look for new self-contacts, a vertex clear of every face keeps a clearance budget and one resting on a face re-tests that face alone. `ClothSim` is the persistent state a live simulation can advance a frame at a time | gtest `Dforce.*` (10): a 30 cm strip hangs at 30.7 cm (the old solver: 260 cm), a skirt stays outside a thigh that swings 45° with edges under 1.2x rest. Synthetic, 4 cores: a 1.5k-vertex skirt on a swinging leg 1.1 s (was 2.7 s of garbage), an 11k-vertex skirt 6.4 s (did not finish in 8 minutes). Not seen on a real garment; the sag of the one-sweep solver is 2% on 30 cm and 7% on a metre of hanging cloth at the default stiffness |
| The firefly clamp goes with the lighting | `fv::lighting::rendererParams` carries `ptFireflyClamp` (16 over the tone mapper's exposure); the host drops it from `appliedParams` after a scene or environment load, which recalibrates the renderer's own, so it is sent again. `rtx.ts` no longer sends it | `test_fv_lighting`; a still begun during a wear keeping the clamp *not seen in the app* |
| Skinned writes wait for the frame before | `AnimationVk::dispatchAnimation` opens with an all-commands → transfer + compute barrier, as the static upload path does, so the matrix upload and the skinning pass wait for the in-flight frame's reads | Compiles and runs; the race was never seen |
| Only a drag or the wheel leaves a still | `NativeClient.sendInput` touches RTX on a move or a wheel; a click (down, up, leave) selects without the switch to DLSS and the 500 ms wait | `rtx.test.ts`; *not seen in the app* |
| Leaving RTX resets the stream encoding | `RtxQuality.stop()` sends quality 92 at 4:2:0, what Real-time wants | `rtx.test.ts` |
| A repeated frame is re-sent only when the quality rose | `encodeLoop` skips a repeat that already went out at full chroma and at this quality or higher; the 95 → 92 of a touch no longer encodes the still again | Input to a *new* frame from a converged still: 50 ms median. The 32 ms measured before was that stale re-encode arriving |
| The newest frame waits for the encoder | `harvest` replaces a frame the encoder has not taken instead of dropping the new one; `/stats` counts them as `replaced` | — |
| A refining still feeds the stream at 20 fps | `FramePacer::setCopyPeriod`, `FrameStreamCreateInfo::refineFps`; paced frames are all still copied | `FramePacing` tests (7). A 64-frame still sends 34–36 frames instead of 65–69 (the image changes every other frame and repeats are skipped) |
| The MJPEG boundary follows each frame | `--frame` once on connect, then `\r\n--frame\r\n` right after every frame's bytes, so a browser that ends a part on the boundary shows the frame at once | The Python client reads it. *Not seen in the app:* check that the last frame of a drag, and a still's full-chroma re-send, appear without a further move |
| OptiX every other frame | `refining()` sends `optixAutoDenoiseInterval: 2` (`optixAutoDenoiseSpp` since the merge; it counts samples, one a frame here); the frame between shows the last denoise, and frames 0 and 1 of a still show the raw accumulation | 64-frame still 5.2 → 4.0–4.2 s (`pipeline-baseline.py`). The two raw frames *not seen in the app* |
| Still samples control removed | The Render tab's samples-per-pixel control for the DLSS refine is gone and `ptSamples` is not sent: the renderer forces 1 under DLSS, so it did nothing | — |
| A hidden window drops the stream | `Viewport.svelte` removes the `<img>` while `document.hidden`; with no client the renderer paces to 10 fps and encodes nothing | *Not seen in the app* |
| Camera topic looked at once per 33 ms | `FvView::publishCamera` stamps its throttle before comparing, so an unchanged camera is built and compared 30 times a second instead of 60 | — |
| Morph topic follows a version | `MorphSet::version()` moves when a dial's value or an applied weight changes; `publishMorphs` republishes on it, so a pose drag no longer walks every channel; the per-figure `touched` flag and its eleven writers are gone | `FigureMorphSet.VersionMovesOnlyWhenAValueOrAWeightChanges` |
| Upstream merged (2026-10-24) | `vk_gltf_renderer` b66fdcf and `nvpro_core2` 471b5df take upstream's c1059f4, 75fd8cb and the CI commit: the OIDN denoiser, `AutoDenoiseSchedule`, the DLSS → OptiX/OIDN hand-off (`DenoiserHandoff`, `dlssHandoffSpp`), the sample loop as a runtime count, accumulation counted in samples (`ptMaxSamples`, `optixAutoDenoiseSpp`; the app's `rtx.ts` renamed), glTF 2.1 instance sets (`ExternalAssetPlacer`; our `mergeUnder` kept on top), `safeOffsetRay` with the hit's offset, `probeCameraMedium`, shadow rays that accept the first hit, `logPipelineStatistics`, `ptSeed`. Our scatter shadow rules, the thin preview flag and the shadow catcher re-applied on the restructured `getShadowTransmission`; `ePtScatterAsThin`/`ePtVolumeDiffuseExit` renumbered after upstream's flags. Protocol 3 | 506 renderer tests, the app's 135. `--tag phase2` against `phase1-rtx`, same scene and settings: the still before and after match (pooled 96×54 mean difference 0.1/255, face 0.25/255, max 6); a 64-sample still 4.0 → 2.5 s at 20.7 ms a frame (was 48.5); moving frame 22.1 → 23.9 ms GPU, 41 → 40 fps; input to frame 58 → 66 ms moving (trials 56–78), 50 → 54 from a still. *The look in the app not yet seen* |
| The camera-medium probe is off for figures | `ptCameraMedium` (default on, upstream's behaviour); the app sends it off with `OPTIONAL`. Upstream's `probeCameraMedium` follows one centre ray through every non-medium surface and calls the camera inside the first medium met from behind: through an eye socket or a mouth that is the inside of the skin, and the still went black at that angle (2026-10-24, Mirel, the view a little off the face) while the thin-preview moving view, which has no medium, looked right | Seen fixed in the app at the angle that went black (2026-10-24) |
| Readbacks are collected as the GPU finishes them | Each ring slot keeps its frame's timeline value (`getFrameSignalSemaphore`); `FrameStream::onUpdate` waits for the slot the frame is about to record into (the application's own wait, moved before `FvHost` takes its input) and, while the loop would otherwise sleep, `vkWaitSemaphores` on the other copies with the pacing start as the timeout, handing each to the encoder as it completes, oldest first. The harvest on slot reuse in `onRender` stays as the fallback | `--tag phase3` against `phase2`, 4K: input to frame at the socket, Real-time 73 → 41 ms (trials 22–50), RTX moving 66 → 56 ms, from a still 54 → 54 ms (its wait is the renderer's variant swap) |
| Input is taken after the GPU wait | Follows from the row above: the wait for the ring slot happens in `FrameStream::onUpdate`, which runs before `FvHost::onUpdate`, so the application's `waitForFrameCompletion` finds the frame already done | Part of the latency numbers above |
| An idle loop runs at 10 fps | `FramePacer::idle`: nothing drawn (`GltfRenderer::drawnFrameCount`, `Resources::drawnFrameCount`) and no request for half a second, the loop paces to `idleFps` (10); the sleep is a condition variable any POST, `/size` or a `/stream` connection wakes at once (the server's pre-routing handler), and `/stats` reports `idle`. The rasterizer stops drawing after one frame unless DLSS is on (`updateFrameCounter`): its image is complete then, and before it drew until the sample cap (2000 by default) | RTX converged still 57 → 10 iterations a second, 16 → 5% of a core; Real-time static view 57 → 10, 20 → 8%. `FramePacing` tests (11) |
| One socket write per frame | The MJPEG part's head, JPEG and tail go as one `sink.write`, with `set_tcp_nodelay` | Not separable from the latency numbers above |
| The pacing sleep at 1 ms | `timeBeginPeriod(1)` for the life of the stream (Windows) | Not separable; the paced Real-time loop runs at 57 fps before and after |
| The renderer owns the switch between its views | Upstream's hand-off, adopted: the app sends everything once on entering RTX (`rendering()` in `rtx.ts`: `dlssEnable`, `optixEnable`, `optixAutoDenoiseSpp 2`, `optixBlendMax`, `ptAdaptiveSampling`, `dlssHandoffSpp 64`, `dlssHandoffDelayMs 500`, `scatterAsThin 2`), and the renderer renders DLSS while the view changes and, half a second after it stops, an accumulation that OptiX denoises on its schedule (at each doubling of the samples during the hand-off, 1 to 32, and the final image; with the hand-off as long as the sample cap the interval never applies), shown blended from DLSS's image over 64 samples. No variant swap, no queue wait, no raw frames at the start of a still. Fork additions on top of upstream: `dlssHandoffDelayMs` (upstream hands off the frame after frame 0, and input arrives slower than frames render: a pause of one frame started an accumulation and a 27 ms denoise the next input threw away, 98% of a core and 13 ms more latency while orbiting), the delay's DLSS frames held out of the accumulation's counts (`dlssHandoffDelayPending`: they ended stills at 41–51 of 64 samples), `scatterAsThin 2` (the thin preview on DLSS frames, the volume walk on the accumulation's, so nothing resets the accumulation at the switch), the stream's still quality from `GltfRenderer::isStill` (`FrameStreamCreateInfo::still`), `render.status` with `still`, `converged`, `complete`, and a DLSS-rendered view never counted as refining (so its frames are paced, closing *Up to 499 unpaced frames*). Protocol 4 | `phase4` against `phase3`, 4K, same scene: a 64-sample still 2.9 → 2.2 s from the view's stop (47 frames; before, 0.5 s of DLSS frames then 2.4 s), its image within 0.35/255 of phase 3's (pooled; `still-phase3-vs-phase4.jpg` and `still-diff-x8.jpg` in the run's folder); the moving frame 23.1 ms GPU (trace 9.4, DLSS 13.6, as phase 1), 41 fps; input to frame 57–69 ms moving and 52–65 from a still over two runs, phase 3's 56 and 54 within that spread; renderer CPU while orbiting 58–80% of a core, phase 3's 53%, not attributed. *The blend from DLSS's image into the denoised one, and the look of the still, need your eye* |
| Adaptive sampling keeps half its count across stills | `updateAdaptiveSampling` restarts a view at half the count the last one settled on instead of one sample per pixel, and climbs from there; the hand-off frame restarts it like frame 0, and the accumulation's own frames (not DLSS's) count toward its five-frame settling | Part of the still time above |
| The DLSS still stays at one sample per pixel | Decided with the hand-off: Ray Reconstruction forces one sample per frame (`samplesPerFrame`), and the still it keeps rendering is its history converging, not an accumulation; `rtxStillSamples` has no renderer side and the Render tab shows no control for it. *Refine with DLSS ignores Still samples* closes | — |
| The volume walk traces only to its next scatter | `sampleFreeFlight` draws the step's free-flight distance before the trace and the ray is traced with `TMax` set to it (`pathTraceOneBounce`); a miss is the scatter, and the traversal to the surface, the any-hit on the way and the hit state are paid only by the steps that reach it. `handleVolumeScatter` takes the drawn distance (`FreeFlight`), so the estimator is the same and only the order of the random numbers changed | `--quick` runs, 4K, the dressed figure, 64-sample stills: the still's path trace 19.9 → 12.0 ms a frame, 2.10 → 1.62 s to 64 samples (46 → 41 frames); the moving view (thin preview, no walk) unchanged; the still's image within 0.03/255 of the one before (pooled), 0.07 on the face |
| The denoise schedule is upstream's | *OptiX denoises every frame at interval 1* closes: `AutoDenoiseSchedule` (merged in phase 2) denoises at sample multiples and the final image, with no frame-0 denoise above 1 spp; the app sends `optixAutoDenoiseSpp 2` | A 64-sample still: 6 denoises during the hand-off (1, 2, 4, 8, 16, 32 spp) and the final one, 7 in all, each 27 ms of GPU with 7 ms of CPU wait (`native.log`); the interval would apply only past `dlssHandoffSpp`, which is the cap |
| The morph flush runs its meshes side by side | `MorphSet::flush` updates its dirty meshes with `jobs::parallelFor` (each mesh's buffers, welder and state are its own) and records the changes afterwards in mesh order | setMany 40 → 21 ms a step on the dressed figure (13 meshes); images identical |
| One set of vertex buffers per mesh | Render primitives over one set of vertex accessors (a mesh's material groups) share one `Scene::VertexSet`: one set of `SceneVk` buffers (the lowest id owns, the others hold its handles), one TANGENT over the union of their indices, one `SkinTask` and one joint-matrix set and skin dispatch per set, one previous-positions copy, one `m_liveVertices` copy; each group keeps its own `RenderPrimitive`, index buffer, BLAS and TLAS instance, and every member is refit after its set deforms. Fixture `deform/two_groups_skinned.gltf` | Scene GPU memory 1083.7 → 922.5 MB, RSS 2851 → 2584 MB; the skin pass 8.1 → 2.4 ms, the reconcile 11.5 → 6.8 ms; raster dial 15.8 → 19.4 fps; images identical |
| The host uploads a mesh once per set; a sparse upload stages its runs | `FvHost` keeps the vertex-set owners of each mesh (`vertexSetOwnersOfMesh`), so a dial queues one `VertexUpload` per mesh instead of one deep copy per group; `GltfRenderer::uploadRuns` turns a sparse upload's indices into runs (gaps under 64 bridged; over 1024 runs or half the vertices means the whole buffer) that `updateBaseGeometry`, `setBaseGeometry` and the static path stage alone | applyMesh 15 → 5 ms a step; raster dial 15.8 → 29.8 fps (Frame 20.2 → 11.8 ms); RTX dial 11.3 → 13.2 fps |
| BLAS refits go out batched | `SceneRtx::updateBottomLevelAS` puts as many refits as the scratch buffer holds side by side into one `vkCmdBuildAccelerationStructuresKHR` (offsets aligned to `minAccelerationStructureScratchOffsetAlignment`) with one barrier per batch; a refit too large for the buffer goes alone | AS update 2.9 → 1.0 ms a deforming frame, the reconcile 5.3 → 3.5 ms (dial) and 3.2 → 1.3 ms (bone) |
| The full weld and a large target's deltas run in parallel chunks | `NormalWelder::full` takes triangle normals in parallel and sums them per render vertex through the adjacency in triangle order (what the serial weld wrote, float for float: a test checks); a target over 16384 vertices adds its deltas in chunks whose found-moved lists are joined in chunk order (the serial order) | setMany 20.4 → 11.4 ms a step (the body's weld 13.7 → 2.9 ms); raster dial 25 → 41 fps, RTX dial 12.2 → 14.2, RTX bone 14.7 → 15.8 |
| Unchanged skin and morph tasks are skipped; only written sets are refit | `AnimationVk::dispatchAnimation` keeps each task's last joint matrices or morph weights (cleared by a base-geometry upload, `invalidateOutputs` after a vertex re-upload) and skips a task whose inputs match; `primitivesWritten()` lists the members of the sets it wrote, which is what the reconcile refits and what counts as vertices written for the DLSS previous positions. `snapshotPrevPositions` returns while DLSS is off and copies everything on its first frame back | the bone drag's reconcile 1.13 → 0.50 ms (Morph or Skin 0.32 → 0.16, AS update 0.84 → 0.33: the meshes the dragged bone does not reach are skipped); the dial drag unchanged, every mesh changing each step |
| Dial timing | `[fv-time] dial:` once a second while dials move: `MorphSet::setMany` per step, pose steps, `applyNodes`/`applyMesh`/`applyRebind` per frame with the uploads and whole-mesh count (`DialTiming`, fv_host.cpp); `fv::timing::Accum` lines for the driver's run, the morph deltas, the partial and full welds and the rig's rebind (`takeSummary`, once a second). The harness's `--drags` measures a dial and a bone drag in each view with the deforming frame's timers and keeps the held-pose frames | Mirel dressed, full-body dial at 60 Hz: setMany 38–41 ms a step, applyMesh 15 ms a frame; phase 6 found the step in the per-mesh flush (deltas + a full weld per mesh), the graph at 0.9 ms |
| Shadow rays stop at the first opaque hit | `TraceShadow` traces with `RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH` in the ray-query, SER and non-SER paths: a `FORCE_OPAQUE` instance ends traversal where it is met instead of after a search for the closest. The non-SER path also skips closest-hit and reads `ShadowPayload::missed`, set in `rmissShadow`; `rchitShadow` and its stage are gone. Any-hit transmission through glass and skin is unchanged, and any committed hit already meant fully blocked, so the image should not change | The renderer and both path tracer variants compile. Not measured, not seen running |
| The Library keeps its place | Each list keeps its scroll position (`LibraryStore.scroll` by `viewKey`, libraryPick.ts) across a product page and across closing the window; Escape undoes one thing (`escapeTarget`: a menu, the color tray, the search text, the product page, the window; the toolbar no longer closes it); a click on a worn piece opens its colors or says it is on (`pickAction`), the Wearing badge takes it off (`takeOffLibraryItem`), a piece still loading ignores a second click (`LibraryStore.busy`); a card's name opens the product page, so a single hair or prop reaches Favourite, Hide, Uninstall and move; Favourites open the color tray; an empty list offers to clear the search and filters | `test/libraryPick.test.ts` (5). Not seen in the app |
| Library pictures served small | `?s=<pixels>` on the `model://` protocol serves a thumbnail fitting that size (thumbs.rs: resized once into `assets/.cache/thumbs`, keyed by path, size and stamp; a picture that already fits passes through), every file carries an ETag with `no-cache` and an `If-None-Match` hit answers a bodiless 304; cards and swatches ask for 256 px (`THUMB_SIZE`), the product page's hero the whole picture. A package's picture is the Runtime/Support image named like its `.dsx`, else any there, else the icon DAZ Studio shows for the folder its loadables share; a thumbnail another package installed is found too | `pnpm assets thumbs`: 251 package pictures (119 → 93 packages without one), 20.7 MB as shipped → 5.5 MB as thumbnails, 1.4 s cold; thumbs 3, protocol 2, library 1 tests. Not seen in the app |
| Colors linked by surface | A loaded asset's material surfaces (`polygon_material_groups`) are kept beside its presentation (`DsfFacts.surfaces`, read for every loadable now; cache version 3, index version 3). A color with surfaces and no `/data` reference goes on the one piece of its product whose geometry has them all, the fewest-surfaces piece of several (`surfaceLink`), on the set when they span pieces; a folder no piece loads (a shader's) no longer counts as an item the color names; a tie between pieces that load the same item goes to the file nearest the color's (`nearest`) | Installed library: colors on a piece 91% → 94%, whole-set colors 760 → 613 on 38 products, 1,630 linked by surface; the audit ratchet 0.88 → 0.93 |
| Installs that know before they extract | An archive's listing (`list`, bsdtar `-tf` or 7-Zip `l -slt`) says what it is: a DIM package (its manifest alone is extracted for the `GlobalID`, `extract_some`) or a plain library archive (the name hash); one whose package is installed is skipped there (`peek_id`), its path kept in `Summary.already_installed_paths` for the banner's Reinstall (`force`). Progress lines count the inputs. Dropping a folder or any archive the backend takes installs it, models dropped with them load; the pickers open where the last pick was made (`lastInstallDir`, the Downloads folder until then); a run that installed nothing says why; the banner names the base figures the new packages need; the Packages list uninstalls a package of its own | A 303 MB `.rar` already installed: skipped in 0.5 s (listing 0.04 s, the manifest 0.02 s) against 6 s to extract; `--force` reinstalls it. installer tests 7. Not seen in the app |
| Compact library | Plain-text `.dsf`/`.duf` are gzipped as the installer places them (`Placement::place`, `compress.rs`, setting `compressInstalls`, default on) and in place for what is installed (`Store::compact`, `assets_compact`, `pnpm assets compact`, the Packages list's Compact button), through a temporary renamed over the file; byte-identical files of 100 KB or more become hard links to one copy. Names never change, so DAZ Studio, uninstall, the metadata cache and the dependency check are unaffected. Package records keep `bytes`, shown per package and in total. A download's promo image beside the archives is kept as the product image | 24.11 GB of plain geometry and presets in 41,678 files → 4.98 GB; 3,241 duplicate copies linked, 4.02 GB; 23.2 GB freed in 122 s on 16 threads, nothing skipped. `fv_parity cases/native_test.json`, warm: the hair's 76 MB geometry read 40 → 60 ms, parse 1,736 → 1,710 ms, the wear 3,324 → 3,368 ms, the case 4,804 → 4,581 ms; positions within the 2e-5 cm run-to-run noise. Not seen in the app |
| Library reads what the files say | The installed library's `.duf` files are read whole once and kept by stamp in `library-meta.json` (version 2, metadata.rs `Depth::Body`): type, author, the `/data` files each refers to, the surfaces and nodes a material sets, and for a loadable no product describes the `presentation` of the asset it loads. A color links to the piece whose item folder it refers to (libraryTargets.ts), to the outfit's "!All" piece when it names several items, to the whole set when no piece loads them all; figure materials go to Skin by surface (Nails, Lips, Mouth, Eyes, Eyelashes); a wearable loading its own geometry beats metadata calling it a material. Every file says what decided its tab and every color how it was linked. Overrides in `assets/.installer/library-overrides.json`: move, attach, hide, favourite. The color tray is drawn, Other items show on a product page, search results wear, Rescan, grouped sidebar, vendor filter, promo images kept, plain-archive names cleaned. The dependency check reads the cache instead of every file. `pnpm library:index` rebuilds the index without the app | Installed library, 17,371 files, against the earlier baseline: colors on a piece 78% → 91%, whole-set colors 1,927 → 760 on 83 → 38 products, Other items 1 → 0, Outfits catch-all cards 351 → 205; 4,888 colors linked by item folder. First full read 3.5 s on 16 threads, then 0.3 s; dependency check 0.27 s from the cache. `buildLibrary` about 330 ms. Not seen in the app |
| Library browses products | One card per package. G8/G9 and Iray/3Delight copies are one piece; a color sits on the piece it recolors, or on the product when it recolors the set. The list defaults to the loaded figure's generation. Recent keeps the last 48 wears. The scan is saved and shown at startup, and a DAZ library pointed at the assets folder is not walked | Installed library, 16,659 user-facing `.duf`: 7,878 cards with 2,044 loose color cards, then 247 products. 7,338 of 9,328 colors (79%) on a piece, the rest on the product, none left as cards. 1,312 pieces merged across a figure or a renderer. `buildLibrary` about 280 ms. No earrings under Hair, no creatures or brows under Characters |
| One renderer for figure, preview and RTX | The DAZ figure (loading, SubD, morphs, ERC formulas, posing, wardrobe and fitting, materials, dForce, GLB export) ported to a Vulkan-free C++ library (`figure/`) hosted in the renderer (`src/fv_*`); the rasterizer is the Real-time preview, the path tracer RTX, both streamed; the panels talk to it by id over loopback HTTP. Deleted the three.js viewer, the web path tracer and the GLB-export-plus-diff RTX bridge, which wrote every feature twice | Parity harness before the TS side was deleted: all seven cases (G9, Mirel, morphs and correctives under a pose, a pose preset) matched positions, normals, skin, bone matrices and morph weights. Native load 0.3–0.45 s per G9 case. P1 orbit and pose felt fast to the user |
| Review leftovers after the cutover | dForce settles again after an edit to a mesh it just draped: the host flushes a frame's edits, reports them, then writes the drape and drains it on its own, so the echo set is gone. Stopping the renderer cuts off texture-server requests in flight (`TextureCalls`, httplib's `Client::stop`) instead of joining workers that wait on a cook. Imported glTF/OBJ models get the host sun (added through the scene editor, left out of the scene tree and of the exported file). A removed item leaves `LoadResult::morphs`. A material preset's whole node chain routes its surfaces (longest known suffix, then the innermost known node). Shape and property presets apply `name://<node>#<modifier>` dials (a geograft's), node `Visible` channels on worn items, and a property preset's material URLs. `pnpm rtx:build` is `pnpm renderer:build` | gtest: `Dforce.anEditToADrapedMeshSettlesAgain`, `Materials.APresetNodeChainNarrowsToTheLongestPartTheSceneHas`, `Presets.aShapeOrPropertyPresetReachesNamedNodesAndReportsVisibility`; the figure suites pass (42). `fv_parity` on the real library: G9 wearing Cai DenimShorts with "01 Undo Zipper Belt" applied its 4 item dials and the belt cutout on 2 surfaces (before, the cutout was ignored); G8F garments refit to G9 (see the footwear item). Not run in the app: shutdown during a cook, an import's sun, the export without it |
| Renderer exit while opening a subdivided scene | `Stencils::transpose()` built its table on first use without a lock, and the HD morphs of a scene at subdivision 2 refine on pool threads at once (`refineSparse`), so two of them built it over each other: an access violation in about one of five loads of `Mirel.fvscene`, 1 in 6 offline. A mutex now guards it, with a test that refines on eight threads against fresh refinements. | 8 of 40 loads crashed; 0 of 80 after |
| Faster strand hair wears and rebuilds | `bindToSurface` binds the item's vertices in chunks on the figure's pool (`jobs::parallelFor`, which the calling thread works on too); a hair's strand directions are measured once per geometry, on the wear's worker (`build::measureStrands`), instead of in every `buildGltf`; big files are read in one go and inflated into a buffer sized by the gzip trailer. Loads, wears and builds log their phases (`fv::timing`, `[fv-time]`), and `fv_parity` times each step. The app's `waitJob` wakes on the jobs topic instead of polling every 100 ms | `cases/native_test.json`, 16 threads: the hair's wear 8.2 → 3.4 s (binding 5.3 → 0.47 s, reading 80 MB 0.29 → 0.04 s); each `buildGltf` with the hair 1.1–1.2 s → 38 ms; the case 11.9 → 4.6 s. Positions match the earlier build to within run-to-run noise |
| Show, hide and take off without a rebuild | `wardrobe.visible` sets `KHR_node_visibility` on the item's nodes in the renderer's scene (`SceneEditor::updateVisibility`: render nodes, TLAS, emitters); `wardrobe.remove` hides the item the same way, and the next rebuild (a wear, a load) leaves it out, so its buffers stay until then. A geograft gives the body its polygons back, an index change, so it still rebuilds. Hidden emitters no longer light the scene (`uploadEmissiveTriangles` kept hidden nodes) | `UpdateVisibilityHidesTheSubtreeAndRebuildsEmitters` test. Not seen running |
| Reset DLSS history after a missed frame | `Dlss::evaluate` sets the reset bit when the drawn frame before it did not evaluate (`Resources::drawnFrameCount`): the accumulate-mode still, a renderer switch, a frame skipped by a pipeline compile, OptiX frames. Frames not drawn after `maxFrames` don't count, so with DLSS left on a move keeps the history | RTX 4080, shader ball, headless: without the reset the old seam is doubled and a screen-space grid sits on the ball; with it that frame is soft and the grid gone (mean difference 6.3/255). The same move with DLSS left on matches to 0.005/255 |
| Motion vectors for deforming meshes | `PrevPositionsVk` keeps each deforming primitive's previous positions (copied in `snapshotPrevPositions` only when a writer ran the frame before), and `dlssPrevHitPos` interpolates the hit triangle's previous corners for the primary guide and the clear-glass replacement surface | The path tracer Slang and the renderer compile. Not seen running |
| A stable alpha edge under DLSS | `stochasticOpacityU` uses `xxhash32` of the render node, the triangle and quantized barycentrics while `ePtUseDlss` is set, so camera and shadow rays agree on a cell and the pattern holds still; otherwise `rand(seed)`. Hashed alpha testing (Wyman and McGuire 2017) was tried and dropped: frizzy, grainy hair | Mirel: the lashes hold still while orbiting; the hair still shimmers (Open) |
| Anisotropic hair | The strand direction is measured on each hair material's cards (each triangle votes with its longest least-shared edge; kept when 70% of the length lies within 20°), now in `figure/materials` (`hair_strands`). `KHR_materials_anisotropy` goes a quarter turn off the strand, with Iray's across-strand α, α / (1 − Glossy Anisotropy), weighted by the glossy layer's share. Of 19 hair `.duf` files with Iray Uber materials, 16 write Glossy Anisotropy 0 and stay round | Noki Veil Fringe Low Bun: all 12 hair materials measured ±90°; the crown and bangs have their sheen as streaks across the strands, judged by eye |
| RTX shader and pipeline caches | The from-file path tracer SPIR-V is stored under `--cacheDir`, keyed by compiler options, search paths, the executable and the Slang build, reused while its sources' size and mtime match; 32 variants kept. The Vulkan pipeline cache is written there as soon as a pipeline misses | Headless: cold start 2.6 s, warm 1.6 s |
| Embedded DLSS path tracer | The DLSS + guide variant is embedded in the executable and picked ahead of the disk cache on a GPU with SER; forced reloads compile from source. A shader change therefore needs a relink | No ~0.9 s Slang compile on an empty cache; embedded against compiled-from-source: mean difference 0.13/255 |
| Textures kept across a full reload | `SceneVk::create` adopts an unchanged file-backed `VkImage` (absolute path, mtime, size, sRGB, mipmaps) instead of reading it again; the texture cache stamps hits by access time, so a cooked file's mtime stays put. This is what keeps a wardrobe rebuild from re-reading every map | Headless: `reused 2 of 2`, a touched file drops it to `1 of 2`. Of 4,199 file-backed images in 160 old-bridge reloads, 3,422 (46 of 52 GB) were reusable |
| Normal maps without a second cook | A cooked normal map goes to the renderer as cooked (`nm=1`) with `FV_texture_flip_green`; the renderer negates the decoded Y. A normal map with a bump blended on, and bump maps as normals (`bn`), are still cooked | One 4096² normal map at `basic`: about 10 CPU-seconds no longer spent. Lit quad: 0.17/255 mean difference against a hand-inverted map |
| Stills converge faster | While a still refines and a client is connected, `FrameStream` no longer sleeps to 60 fps; it copies out only the frames the stream is due (`frame_pacing.hpp`) | `FramePacing` tests (6). The speed-up was not measured |
| Stream encoder | stb → libjpeg-turbo 3.2, 4:2:0 while moving and one 4:4:4 frame once converged; `rtxMaxPixels` defaults to 8.3 MP | RTX 4080: 2.3 MP 25 → 57 fps, 4K 7 → 54 fps |
| Optional renderer parameters sent alone | `nvpro_set_parameters` rejects a whole batch over one unknown name; `RtxQuality.start` sends `OPTIONAL` parameters (`ptVolumeDiffuseExit`) one by one, so an older build keeps the rest | Found when an older submodule left the still view on DLSS-RR with flat pink skin |
| Texture cook resize and mips | The base resize uses the mips' area filter (parallel, linear light); colour maps averaged by alpha; cook slots weighted by size | 2500² resize 559 → 75 ms, cook 665 → 192 ms |
| Normal map compression | Normal maps cook at BC7 `basic` instead of `ultra_fast` | Pore normal map, angle error mean / worst: 7.0° / 71° → 2.8° / 31°, about 10× the cook time |
| Cooked texture serving | `read_levels` validates a cache file's header and index, then reads only the levels it sends; a damaged entry is cooked again. Paths handed to the renderer get the same check (`cooked_checked`); `cached=1` answers without cooking | 8K entry at 4K: 70–85 → 11–19 ms |
| Texture decode limit | `image`'s 512 MiB default raised to 3 GiB (`MAX_DECODE_BYTES`) | A 16K source cooked |
| Interrupted cache writes | Leftover `*.tmp<pid>` files older than ten minutes are swept when the cache opens and on Clear (`TexCache::sweep_tmp`) | — |
| Protocol threads | `spawn_blocking` instead of a thread per request | 600 reads: 62–108 → 11 ms |
| Path canonicalization | `dunce::canonicalize` replaces a lossy hand-written strip | — |
| Library scan | `jwalk` parallel walk; thumbnails looked up among the files walked | 60k `.duf`, cold: 930 → 280 ms |
| Library grid | Virtual grid (`components/virtualGrid.ts`) replaces the 600-card cap | 20k items: ~30 cards in the DOM; reopen 88 → 24 ms |
| Library search and order | Every typed word must match, in any order (`libraryText.ts`); each source is sorted on its own and the three merged in one pass | — |
| Morph panel | Flat rows (`morphList.ts`) windowed as one column; search finds every match; search, "active only" and scroll position survive a tab switch (`morphUi`) | 3,000 morphs: 18–25 rows in the DOM, 429 of 429 search matches |
| Slider input once per frame | The morph and pose panels keep the newest value per channel and send it once per animation frame (`frameBatch.ts`) | `test/frameBatch.test.ts`: a half-second drag is 30 sends at 125 Hz and at 1000 Hz |
| Missing-dependency scan | `missing_dependencies` reads and gunzips `.duf` files on rayon | 600 files: 3.3 → 0.85 s |
| Dependency check reads each package once | `package_references` keeps what a package's `.duf` files refer to for the session (`refcache.rs`) | `refcache.rs` tests (5) |
| Installs leave no orphaned files | Files placed through `Placement` (`placement.rs`), the package record written last; a failure removes what the install created | `placement.rs` tests (5) |
| Manifest parsing | `quick-xml` replaces the hand-written tag scanner | — |
| Loose-folder install | `walkdir` replaces a hand-written recursion | — |
| Settings file | `set_settings` writes through a temporary file and renames it; an unreadable file is kept as `settings.json.bak` | Unit tests |
| Disk commands off the main thread | Settings, mounts, `list_dir`, `assets_dir`, `samples_dir`, `write_file` and `scan_library` run in `spawn_blocking` | — |
| DSON parsed by SAX | `parseDoc` streams the bulk tables into `Rows` while nlohmann's own tree builder makes the rest (`figure/dson/parse_sax.cpp`); a table holding anything but rows of numbers falls back to the tree parse | Equality tests over the test library and the real hair files; the hair's 76 MB geometry 1768 → 807 ms, `Figure::load` 574 → 492 |
| Parsed DSON files cached on disk | Files of 2 MB and more under `<cacheDir>/dson/<hash>.fvd`: the tree as CBOR, the tables raw, stamped by path, size and mtime, written on a pool thread after the parse (`figure/dson/parsed_cache.cpp`); `fv_parity --cache` | Round-trip and stale-stamp tests; `fv_parity`: the hair's wear step 2015 → 1278 ms warm (cached 16 MB 130 ms in place of read 60 + parse 583) |
| A wear's textures decoded on its worker | `SceneVk::prefetchImage` decodes the resolved images into a pool the next `createTextureImages` takes from, keyed as the reuse pool is (minus the mipmap flag, which `create()` sets only once it runs); the host calls it after resolving a load's or a wear's textures | Outfit `loadModel` 181 → 124 ms, add-ons 87 → 67, first load 76 → 50 (warm file cache; cold, 228 ms of decode left the render thread) |
| Strand directions once per mesh, in parallel | `weldPositions` shared by a hair mesh's materials (`measureStrands` welds each mesh once); the votes counted in parallel chunks, concatenated in triangle order (`hair_strands.cpp`) | `strands` lines identical; strand directions 557 → 277 ms on the hair wear |
| Followers projected on the wear's worker | The `wearBase` hop also takes the body's active targets (`Figure::activeBodyTargets`); `prepareWear` projects them per bound part on the pool and lists the item's Morphs folders; `Follower::preprojected` seeds `addFollower` | Test: bit-identical to projecting at commit; commit on the render thread, outfit 141 → 44 ms, hair 139 → 26 |
| A wear and a load timed in parts | `[fv-time]` scopes for the worker (parse, bind, strands, textures, project followers) and the render thread (`wearBase`, `commit`, `compose`: buildGltf wait, merge, `loadModel` with parseScene, tangents, textures, BLAS and TLAS), a `wear summary` line; the results page reads them as the Load group | `scripts/baseline-report.py`, `output/baseline/index.html` |

---

## Checked and rejected

| Candidate | Why not |
|---|---|
| Skin traced as opaque (no any-hit) | *Measured 2026-10-24:* `FORCE_OPAQUE` on materials with diffuse transmission alone (tied to `ptVolumeDiffuseExit`, whose shadow rays treat skin as opaque anyway) left the still's trace at 12.0 → 12.1 ms a frame and the moving trace at 9.7 → 9.8: skin's any-hit returns 1 at once and costs nothing measurable. Hair's any-hit is the one that costs (opacity micromaps). Reverted. |
| Binding: starting the ring search at the first ring with an acceptable triangle | *Measured 2026-10-25:* a breadth-first ring table per limb mask, so a strand near the torso would not widen through cells its filter rejects. The hair's search was 480 ms without it and 491 with, the outfit's 96 both ways: the cost is the per-vertex closest-triangle work over 300k strand vertices, not rejected cells. Reverted. |
| Coalescing `pose.set` like `morph.set` | *Checked 2026-10-25:* the app and the harness send one `pose.set` a frame and the formula graph runs in 0.9 ms a step (`[fv-time] driver.run`): nothing to save. Left as it is |
| A denoise interval of four samples | *Measured 2026-10-24* (`--param optixAutoDenoiseSpp=4`): 1.62 → 1.57 s to 64 samples, the same denoises (1, 2, 4, 8, 16, 32 and the final): with the hand-off as long as the sample cap the schedule denoises at the doublings only, and the interval never applies. Seven denoises of 27 ms are 0.2 s of a 1.6 s still. |
| A material coherence hint for SER | *Measured 2026-10-24:* `ReorderThread(hitObj, materialID & 0x3F, 6)` in place of the plain hit-object reorder: the still's trace 12.0 → 13.3 ms a frame, the moving trace 9.7 → 9.5, within the noise and no better. The hit object's own sort already separates the hit groups the scene has; the materials' shading does not diverge enough to pay for the sort. SER itself is worth a third (`ptUseSER=false`: moving trace 9.2 → 13.8 ms, the still's 19.9 → 28.5). Reverted. |
| Dense glTF morph targets for DSON | Hundreds of targets per figure; morphs are applied as sparse CPU deltas with normals re-welded around what moved, and sent as sparse vertex uploads. |
| meshoptimizer | Figures shouldn't be simplified, and reordering vertices breaks the DSON vertex mapping. |
| fast_image_resize | The cooker's own area filter resizes too: no dependency, no second filter to drift from the mips. Decoding and BC7 encoding dominate a cook. |
| BC4 for grayscale maps | Half the size, but well below BC7: 51.7 vs 69.8 dB on a roughness-like map, 41.6 vs 48.4 dB on a bump map. The renderer reads cooked textures as they are. |
| basis-universal | BC7 is better on desktop GPUs. |
| xxh3_128 for the texture cache key | One 64-bit FNV already makes a collision about 1 in 10¹¹ at the entry counts a 20 GB cache holds. |
| Changing the installer's FNV hash | It would change existing package ids. |
| zune-jpeg / faster PNG | `image` 0.25 already uses zune-jpeg and png with fdeflate. |
| simd-json / sonic-rs | Rust only parses small settings and package JSON. |
| virtua / `content-visibility` for the library grid | With rows of equal height the arithmetic is a few lines; `content-visibility` still creates every node. |
| `max-age` on thumbnails | Root ids (`r0`, `r1`…) follow mount order, so a cached body could be another folder's image after a restart. Done instead (2026-10-25): an ETag with `no-cache`, so the webview revalidates and gets a bodiless 304 while the file is unchanged. |
| win32job / process-wrap | The job object code is about 25 correct lines. |
| notify (file watching) | A refresh flag already exists. |
| Debounce helpers, tauri-plugin-store, chrono | A few lines each, already correct. |
| nvJPEG / NVENC for throughput | libjpeg-turbo already reaches 4K at the render rate. Reopened for latency: see "JPEG encoding costs about a frame at 4K". |
| Keeping DLSS history across a refine still | The reset after a still is the measured fix in Done ("Reset DLSS history after a missed frame"): without it the old seam is doubled and a screen-space grid sits on the ball. |
