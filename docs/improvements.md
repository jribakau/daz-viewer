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
the work in is [pipeline-roadmap.md](pipeline-roadmap.md).

There is no benchmark since `bench/` was deleted. The renderer's own headless benchmark
(`benchmarking.cpp`, `HEADLESS_SUMMARY`) times frames; loads, wears and dial drags have no gate.

Effort: **S** = hours, **M** = a day or two, **L** = multi-day.

---

## Open: known issues

Left by the cutover and its 2026-10-24 review. None of the host code has run against a real DAZ
library on the development machine.

- **The renderer resets the firefly clamp on every load** — S. *Checked 2026-10-24:*
  `GltfRenderer::calibrateFireflyClamp` sets `fireflyClampThreshold` (the `ptFireflyClamp`
  parameter) from `defaultFireflyClamp()`, and `finalizeSceneSetup` calls it, so every `loadModel`
  does: every compose, wear and scene load. HDR environment loads call it too. The app sends its
  clamp (16 / exposure, `lib/native/rtx.ts`) only when it switches between the moving and the still
  view, so a load that lands after the still began converges on the renderer's own clamp, the one
  that dulls catchlights, until the next orbit. An exposure change leaves the moving view's clamp
  stale as well. Send the clamp with the lighting (`fv::lighting::rendererParams` already has the
  exposure) and drop it from `appliedParams` after a load or an environment change so the host
  sends it again.
- **Skinned writes have no barrier against the frame before** — S. *Checked 2026-10-24:* the static
  upload path in `GltfRenderer` orders the previous frame's readers before its copy (an
  `ALL_COMMANDS` → `COPY` barrier). The skin path's first barrier (`AnimationVk`) is transfer →
  compute, so the skinning shader's writes to the vertex buffers are not ordered after the frame
  in flight that still traces or rasterizes them. The only other cover is the barrier in
  `PrevPositionsVk::cmdCopy`, and `snapshotPrevPositions` returns early in a session that never had
  DLSS on, which is Real-time. One barrier at the top of `reconcileAnimationGpuState`. *Not seen.*
- **Refine with DLSS ignores Still samples** — S. *Checked 2026-10-24:*
  `PathTracer::setupPushConstant` sets `numSamples = 1` whenever DLSS is on, and the DLSS variant
  compiles the sample loop out (`#if !USE_DLSS_SHADER` in `gltf_pathtrace.slang`), so
  `ptSamples: rtxStillSamples` does nothing and this refine mode runs at 1 spp. Make the loop a
  runtime branch (Ray Reconstruction takes more than one sample per pixel), or drop the setting.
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
    seconds for a dressed figure, where copying the `fv::Figure` would be instant.
  - *Not verified:* whether **Save image** (`screenshot`) includes the markers and the gizmo, which
    are drawn on the tonemapped image.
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
- **Genesis 8 footwear sinks a little into a Genesis 9 foot** — S–M. Footwear is refitted with a
  foot box, not the base-mesh shape correction. Boho Sandals (G8F) on Genesis 9 at rest: 10% of
  vertices more than 1 mm under the skin, 1.4% more than 5 mm (straps over the toes, by the
  numbers). The G8F Basic Wear tank top and shorts, which take the shape correction, have none past
  1 mm (0.004% and 0%). Measured with `fv_parity`'s `fit` step; not seen rendered. Push footwear
  vertices out as `pushOut` does for other items, keeping the sole's offset.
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
  - *Undo across a renderer restart* — M. The history is cleared, since props come back with new
    ids; the crash recovery opens the autosave instead.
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

### Latency: the view following the mouse

- **The MJPEG boundary comes before each frame** — S. *Checked:* `FrameStream::Impl::serve` writes
  `--frame`, the headers and the JPEG, then `\r\n`. If WebView2 ends a part only when the next
  boundary arrives, ignoring `Content-Length`, every frame shows one frame late, and the last frame
  of a move (and the 4:4:4 re-send of a still) waits until something else changes. Send the boundary
  once on connect, then after each frame. *Not verified:* the browser's behaviour. Stream one
  distinctive frame and see whether it appears.
- **Readbacks are collected two frames late** — S–M, ~33 ms at 60 fps. *Checked 2026-10-24:*
  `FrameStream::onRender` harvests a ring slot only when `getFrameCycleIndex()` comes round to it
  again, and headless has two frames in flight (`createFrameSubmission(2)`), so a copy waits two
  loop periods however early the GPU finished. The harvest memcpys 33 MB (4K RGBA) under `rawMutex`
  on the application thread while the frame is recorded, so it also delays that frame's submit.
  S: keep each slot's timeline value when its copy is recorded and `vkWaitSemaphores` on it in
  `FrameStream::onUpdate`, with the pacing deadline as the timeout. M: the encoder thread waits and
  reads the mapped buffer directly, with three or more slots and an "owned by the encoder" flag.
- **The encoder keeps the oldest waiting frame** — S. *Checked:* `harvest` returns when `rawReady`
  is set, dropping the new frame and keeping the stale one. At 4K, encoding (~18 ms) is slower than
  a frame, so the frame that waits should be the newest. Do this before skipping the idle copy
  (below): with no new frames while idle, a dropped last frame of a move would never be replaced.
- **Input and camera are taken before the GPU wait** — S, in `nvpro_core2`. *Checked:*
  `nvapp::Application` calls every element's `onUpdate` (so `FvHost::onUpdate`: input, camera,
  gizmo, the figure's pump) before `waitForFrameCompletion`, so a GPU-bound frame renders input up
  to a frame old. In headless, take it after the wait. *Checked 2026-10-24:* it bites only when
  the GPU is the bottleneck. When the stream paces the loop, input is already taken late:
  `FrameStream` is added before `FvHost` (`main.cpp`), so its pacing sleep comes first.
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
- **Three socket writes per frame, with Nagle on** — S. *Checked:* nothing calls `set_tcp_nodelay`.
  Turn it on, and build the head, JPEG and tail as one buffer per client. Little gain is likely on
  loopback.
- **A converged still is encoded again when the quality drops** — S. *Checked 2026-10-24:*
  `encodeLoop` skips a repeated image only when `lastFullChroma && lastQuality == wantQuality` and
  re-sends it at 4:4:4 otherwise. The first touch after a still lowers `streamQuality` from 95 to 92
  (`interactive()`), so the unchanged frames still in the readback ring are encoded once more at
  full chroma: a slow encode of the image already on screen, just as the drag starts. The header
  (`setQuality`) says a still is re-sent "when they rise". Re-send a repeat only when the quality
  or the chroma rose.
- **Refine frames keep the encoder busy** — S. *Checked 2026-10-24:* while a still refines and a
  client is connected, `FramePacing` copies out a frame every 1/60 s, and `refining()` asks for Q95
  at 4:4:4, which at 4K takes longer than a frame (*not measured*). The encoder is never idle, so
  the first moving frames of a drag wait behind a still frame's encode, and are dropped (see the
  oldest-frame item). A converging still needs 15–20 frames a second: give the pacer a refine
  copy period.
- **Leaving RTX keeps the still's stream encoding** — S. *Checked 2026-10-24:* `RtxQuality.stop()`
  only clears the timer, and nothing else sends `streamQuality` or `streamFullChroma`, so after an
  RTX still the Real-time view streams every frame at Q95 4:4:4. Reset them on stop, or let the
  renderer pick them by mode (see "Open: structure").
- **A click throws away a converged still** — S. *Checked 2026-10-24:* `NativeClient.sendInput`
  calls `rtx.touch()` for every viewport event, `down`, `up` and `leave` included, so a click to
  select switches to DLSS, waits 500 ms and accumulates from zero. Touch on a move with buttons and
  on a wheel only. A selection change still restarts accumulation (`selectSceneNodeFromScript`
  calls `resetFrame()`), without the switch of mode.
- **The pacing sleep may run at the default timer resolution** — S, *Not verified*.
  `FrameStream::onUpdate` paces with `sleep_until`, and nothing on the headless path calls
  `timeBeginPeriod` (nvapp does in its windowed `FramePacer` only). At 15.6 ms granularity the loop
  would settle near 32 or 64 fps; the measured 4K 54 fps suggests something else in the process
  raises it. Check `/stats` fps while orbiting; if it is off, `timeBeginPeriod(1)` in `onAttach`.

### Work done when nothing changes, and stalls

- **An idle view still copies 33 MB 60 times a second** — S. `tonemap()`, the copy, the memcpy and a
  full `memcmp` (*Checked:* `frame_stream.cpp`) run on an identical image: ~40% of a core and
  ~4 GB/s of memory traffic beside the webview, in Real-time as much as in RTX. The renderer should
  expose a counter that changes only when the image does; `FrameStream` skips the copy while it is
  unchanged and re-encodes its last frame for the 4:4:4 re-send. *Checked 2026-10-24:* with no client
  it still copies at 10 fps and encodes frames nobody reads (`copyFrame` doesn't look at
  `clients`). It needs the newest-frame hand-off first (see above).
- **Up to 499 unpaced frames after every interaction** — S. `isRefiningStill()` is
  `frameCount >= 1 && frameCount < maxFrames`, and the app sends `ptMaxFrames` 500
  (`rtxMaxFrames`). Each pause runs the rest as fast as the GPU allows, in the DLSS refine mode too,
  where Ray Reconstruction stops improving after a few dozen frames. Don't count DLSS frames as
  refining, or cap them. Once the frames run out, sleep on a condition variable that a command, an
  input, a client or a resize wakes. *Checked 2026-10-24:* `isRefiningStill()` is also true for
  DLSS frames once the camera stops, so the 500 ms before the app switches to the still run
  unpaced too, and `render.status.refining`, which Export waits on, can't tell them from
  accumulation.
- **OptiX denoises every frame at interval 1** — S. *Checked:* the still view sends
  `optixAutoDenoiseInterval: 1` (`refining()` in `lib/native/rtx.ts`), and `denoiseOneShot` begins
  with a queue wait and ends with a CUDA stream sync, so the GPU idles on the denoiser instead of
  tracing. Denoise at frames 1, 2, 4, 8… up to the configured interval (a pure function, easy to
  test), in the renderer. *Checked 2026-10-24:* `denoiseOneShot` runs while the frame is recorded
  and reads the previous frame's `eImgRendered` ("always one frame behind"). The first still frame
  therefore shows the last DLSS image refiltered with albedo and normal guides from the previous
  still, possibly another camera position, and the last accumulated frame is never denoised. Skip
  the frame-0 denoise and keep the DLSS frame on screen until frame 1's is ready. Upstream c1059f4
  has an `AutoDenoiseSchedule` that denoises the final frame; take it with the merge (see "Open:
  structure"). Until then the app can send an interval of 4 to 8.
- **OptiX blocks four times per denoise** — M. `denoiseOneShot` waits on the queue, submits and waits
  for the image-to-buffer copy, syncs the CUDA stream, and submits and waits for the copy back. Its
  buffers are float4 (~530 MB of copies at 4K), and it logs a line every frame. `vk_cuda` already
  has the semaphore helpers to make it asynchronous. Use half4 buffers, and drop the log line.
- **Switching between moving and still stalls the queue** — S–M. *Checked:* the app toggles
  `dlssEnable` on every still and every move, which changes `makeVariantKey`, so
  `PathTracer::prepareFrame` swaps the shader variant (a queue wait, a synchronous compile on a cache
  miss). Key the variant on whether the Ray Reconstruction feature exists, since the runtime flag
  already gates it. *Checked 2026-10-24:* that alone would cap the still at 1 spp, since the DLSS
  variant compiles the sample loop out (`#if !USE_DLSS_SHADER`) and carries the guide scratch. Make
  the loop a runtime branch first, which also fixes "Refine with DLSS ignores Still samples".
- **Headless builds the whole ImGui UI every frame** — S–M. *Checked:* `renderUI()` runs unless
  benchmarking. Estimated 0.5–3 ms of CPU per frame. First move the state wiring that lives in
  `renderUI` (the selection callback, `m_agentic.tick()`).
  *Checked 2026-10-24:* the early return in `onUIRender` must keep `m_cameraManip->updateAnim()`
  (camera transitions, `camera.frame`) and the `applyPending*` calls before it. Agentic is off in
  our build (`-DUSE_AGENTIC=OFF` in `setup.ps1`). The comment "a headless stream has no UI pass" in
  `selectSceneNodeFromScript` is wrong.
- **A hidden window keeps the renderer at full speed** — S. *Checked 2026-10-24:* `clients` drops
  only when the socket closes, and `Viewport.svelte` keeps `/stream` open while the renderer runs;
  nothing handles `visibilitychange` or a minimized window. A minimized app keeps refining
  (unpaced, up to `ptMaxFrames`) and encoding at 60 fps. Drop the `<img>` source while hidden.
- **The camera topic is built every idle frame** — S. *Checked 2026-10-24:* `FvView::publishCamera`
  returns on an unchanged camera before it sets `m_cameraAt`, so the 33 ms throttle never applies
  and a JSON object is built and compared every frame. Set the time before comparing.
- **A pose drag walks every morph channel** — S. *Checked 2026-10-24:* `poseSet` marks the figure
  `touched`, so `publishMorphs` visits every channel (`weightOf` and a lookup each) though no dial
  moved. Mark it only when a corrective's weight changed.
- **Every material group is a full copy of its mesh** — M, high. *Checked 2026-10-24:* `gltf_build`
  writes one primitive per material group, all sharing the mesh's POSITION, NORMAL, TEXCOORD and
  skin accessors and differing only in `indices`. The renderer keys render primitives by
  attributes and indices (`generatePrimitiveKey`), so each group gets its own vertex buffers
  (`SceneVk`), skin task and GPU skin buffers, a skin dispatch over every vertex of the mesh
  (`pc.vertexCount = task.weights.size()`), its own `m_liveVertices` and previous-position copies,
  and, when normal-mapped, its own TANGENT accessor. A bone drag on a body of G groups skins it G
  times a frame, a dial stages G full buffers, and memory holds G copies. Split each group's
  vertices in `gltf_build`, with a per-group remap that the indices and the host's vertex uploads
  go through, or share one vertex set and skin task per POSITION accessor in the renderer with a
  BLAS per group. G per figure *not measured*.
- **Vertex uploads stage whole buffers** — S–M. *Checked:* a sparse upload (`queueVertexUpload` with
  `indices`) patches the CPU copy, then stages the full primitive (`updateBaseGeometry`, or
  `appendBuffer` from offset 0), and the host sends a dial's change to every render primitive of
  the mesh, one per material group (see the item above). Upload the dirty range only, and skip
  unchanged normals.
- **Every reconcile re-skins and refits everything** — M. `updateBottomLevelAS` refits every morph
  primitive and then every skin task (a primitive that is both is refit twice), and
  `dispatchAnimation` skins and morphs everything, on any pose change, vertex upload, rebound skin or
  animation frame. Skip a task whose joint matrices and morph weights match the last upload, mark
  only the uploaded primitive, and dedupe the two lists. *Checked 2026-10-24:* joint matrices are
  computed and staged once per skin task, not per skin: every group of a mesh shares the skin and
  the reference node, so a pose frame computes and uploads G identical sets. Key them by skin and
  reference node.
- **BLAS refits run one at a time** — S. *Checked:* one `cmdUpdateAccelerationStructure` per
  primitive on the same scratch address, with a barrier after each. One batched call with per-
  primitive scratch offsets and one barrier lets 30–80 primitives overlap.
- **Deforming BLASes are only ever refit** — S–M. Built in the load pose and refit after; a pose far
  from it inflates the boxes and slows every later trace. Once a pose settles, or every K refits,
  rebuild them with `PREFER_FAST_TRACE`, batched as above.
- **Editable sessions never compact** — M, mostly memory. `--stream` implies editable, so every BLAS
  gets `ALLOW_UPDATE`, none is compacted, and the full build scratch stays allocated. Choose flags
  per primitive and compact those that don't deform.
- **Previous positions are copied for every deforming primitive** — M, low. *Checked 2026-10-24:*
  after a frame that wrote vertices, `snapshotPrevPositions` copies the whole position buffer of
  every skinned, morphed and live-edited primitive (G times per mesh, see the material-group item),
  and keeps doing so after DLSS is turned off, since it is gated on `prevPositions.hasBuffers()`.
  Gate it on DLSS, or ping-pong the position buffers so the previous frame is a swap.
- **A dial step evaluates the whole formula graph on the render thread** — M, *not measured*.
  `MorphSet::setMany` runs `FigureDriver::run`, which visits every channel and evaluates every
  output of the graph, then sets the rig's driven values and centre offsets; a pose step does the
  same through the rig. Time it with `fv::timing` before narrowing it to what the changed dials
  reach.
- **Every texture staged at once on load** — M. `createTextureImages` decodes every image, then
  stages all of them into one command buffer; submit in batches of a few hundred MB. It matters most
  on a cold cache, where the sources go in uncompressed (see the known issue above).
- **Every load generates tangents for the whole scene on the render thread** — M. *Checked
  2026-10-24:* the figure glTF has no TANGENT, so `loadModel` runs `createMissingTangentsForModel`
  over every normal-mapped group of every figure, one serial face loop each, and resizes
  `buffers[0]` once per primitive, which can copy the whole composed buffer. It is part of a wear's
  `loadModel` time (0.25 s measured; its share *not measured*). Write tangents in `buildGltf`,
  which runs on a thread per figure; that is also where tangents that follow a dial belong (see
  "Tangents that follow a shape dial").

### GPU cost per frame (path tracer)

- **Skin runs any-hit on every ray** — S–M. `getInstanceFlag` (`gltf_scene_rtx.cpp`) sets
  `FORCE_OPAQUE` only when transmission and diffuse transmission are both 0 and the alpha mode is
  `OPAQUE`. DAZ skin has diffuse transmission, so `rahitMain` runs for every skin candidate only to
  return 1. Decide opacity from what changes shadows (alpha, transmission × (1 − scatter), the
  shadow-transmission flag), and refresh the instance flags when those change. *Checked 2026-10-24:*
  diffuse transmission never enters `getShadowTransmission`, and with `ptVolumeDiffuseExit` on (the
  app sends it) a shadow ray treats skin as opaque in both modes. If diffuse exit is off,
  `volumeScatterNEE` needs skin's any-hit from inside, so tie the flag to it.
- **Every texture is sampled at mip 0, on every bounce** — S. *Checked:* `texGradScale` defaults to
  0 and the app doesn't send it, so each incoherent bounce fetches full-size 4K maps. Keep the camera
  ray sharp for Ray Reconstruction, and use the ray-cone footprint, or a fixed mip bias, from the
  second hit on. *Checked 2026-10-24:* still so; the app doesn't send `ptTexGradScale`.
- **Opacity micromaps for hair and lashes** — M as an export step in `gltf_build`, L as a GPU baker.
  The renderer reads `EXT_mesh_opacity_micromap` but nothing bakes one, so hair pays the full any-hit
  on every card layer. A 4-state bake from mip 0 × base-colour factor × vertex alpha matches the
  alpha test exactly at texels of 0 and 1; the states are barycentric, so skinning keeps them.
  Likely the biggest hair win, most of all for self-shadow rays. *Not verified:* the refit path with
  micromaps, and hardware support.
- **SER reorders without a hint** — S. `ReorderThread(hitObj)` runs with one hit group, so the sort
  is only hit versus miss. Pass a material class (hair, skin, eye, other, inside or not) as the hint.
- **`ptOptimalShader` is off by default** — S. Iridescence, dispersion, retroreflection, spec-gloss
  and unlit stay compiled in. Turn it on and compare register counts and occupancy. With it on, the
  scene's feature set is in the variant key, so a material edit that adds or removes a feature
  recompiles the path tracer synchronously in headless.
- **Too much state is live across `TraceRay`** — M. `PathTracerState` carries the DLSS guide scratch
  through every bounce, though all but `specularHitDist` is final at the first hit; `ePtScatterAsThin`
  is a push-constant flag, so the interactive variant still contains the volume walk. Write the
  guides at the first hit, and make the flag a specialization constant.
- **The volume walk traces a full ray at every scatter** — M, high. *Checked 2026-10-24:* path rays
  keep `TMax = INFINITE`. Each step of a walk inside skin traces to the next surface, builds
  `getHitState` for it, and only then does `processVolumeSegment` sample the scatter distance and
  test it against the hit. With a free path well under a millimetre almost every step scatters, so
  almost every step pays a closest-hit traversal, with skin's any-hit, and a hit state it throws
  away. Sample the distance first and trace with `TMax` set to it: a miss is a scatter with no hit
  state, a hit is handled as now. The estimator is the same; only the order of random numbers
  changes. Skin is most of a figure's still, so this is likely the biggest convergence win.
- **Every still restarts adaptive sampling at 1 spp** — S. *Checked 2026-10-24:*
  `updateAdaptiveSampling` sets `numSamples` to 1 at frame 0, holds it until frame 5, then adds one
  sample a frame while the trace stays under 80% of the performance target, which the app never
  sends (`eBalanced`, 33 ms). The first still frames are 1 spp volume frames, each with a blocking
  OptiX run, and once the target is reached a move waits behind a ~33 ms frame (the variant swap's
  queue wait). Keep the last count between stills, grow it multiplicatively, and send a target
  that keeps a still frame short.
- **Punctual lights are picked uniformly** — M. *Checked 2026-10-24:* `sampleLights` picks
  `int(rand * numPunctual)` with a selection pdf of `punctualWeight / numPunctual`; emitters and the
  environment have alias tables. With a key light and dim fills, the fills get as many shadow rays
  as the key. A power-weighted alias table on the host, and the light/environment split by power
  (the fixed 50/50 below).
- **Smaller items:** with the camera moving, `traceSelectionRay` adds a camera ray per pixel every
  frame (reuse the path's first hit); the still-mode SSS walk builds `getHitState` before it knows
  whether a scatter comes first (the volume walk item above); `maxPipelineRayRecursionDepth` is 2 where 1 would do; the last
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
  the G9 add-ons, an outfit and strand hair), 4.6 s in all after the fixes in Done (11.9 s before).
  The host logs the same phases (`[fv-time]`) to `native.log`. Biggest first:
  - **Parsing huge DSON files** — M. The hair's geometry is 76 MB of plain JSON: 1.76 s to parse,
    and its UV set (11 MB) 0.28 s. `parseDoc` builds the whole nlohmann tree (objects are vectors of
    pairs) and then packs the number tables. A SAX parse that writes the tables straight into `Rows`,
    or a binary cache of the parsed file keyed by path, size and mtime, would remove most of it.
  - **Binding strand hair to the body** — S–M, 0.47 s on 16 threads. Strands far from the body widen
    the ring search; a cap on the search distance, or binding only the strand roots and carrying the
    rest along each strand, would cut it.
  - **Measuring strand directions** — S, 0.5 s on the wear's worker: each hair material welds the
    whole mesh again (`strandVotes`). Weld once per mesh.
  - Smaller: the hair's `mesh::build` 0.19 s; indexing the G9 morph folder 0.11 s per load
    (`fs::relative` and about ten regexes per file); the hair's `commitWear` 0.12 s on the render
    thread (follower projection).
  - Positions are not bit-identical run to run (within 2e-5 cm): morph deltas are summed in an order
    that follows memory addresses.

---

## Open: library, installer, features

- **The installer** — M. No cancel (`extract` blocks on the extractor), progress is the last line
  only, and no free-space check while nested archives stage at two to three times the bundle.
- **Archive extraction fallback** — S / L. One extractor is chosen for good (Windows `tar.exe` over
  7-Zip). S: retry with 7-Zip when bsdtar fails (older Windows 10 `tar.exe` builds may not read LZMA
  `.7z`, not verified). L: extract in-process with `zip` + `sevenz-rust2` + `unrar`, for per-entry
  progress; three crates, `unrar` is C++ under its own licence.
- **The texture cache's size and place** — S. `set_cap` is never called (20 GB always), and the cache
  sits under app-local data on the system drive.
- **DAZ Studio instances** — M, needs a sample scene. A node instance or an instance group
  (UltraScatter and similar) has no geometry of its own; `figure_loader.cpp` skips it. `gltf_build`
  could write `EXT_mesh_gpu_instancing`, which the renderer reads. First get a scene saved from DAZ
  Studio with both kinds; field names come from the Diffeomorphic Blender importer ("Instance
  Target", "Instance Mode", `instance_items`), and whether an instance's transform composes with the
  target's is unverified.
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
  - **Morph usability:** favourites and recently changed dials.
  - **Posing:** mirror left ↔ right.
  - **Library:** several DAZ content folders.
- **Bounded protocol reads for HDDs** — untested. `protocol::handle` runs on tokio's blocking pool
  (512 threads); fewer parallel reads would need a limit of our own.
- **Verbatim paths sent to the frontend** — edge case. `dunce` keeps the `\\?\` prefix where
  stripping it would break a path, but `assets_dir` and `cached_texture_path` replace `\` with `/`,
  which a verbatim path doesn't allow. Those folders don't hit the cases that keep the prefix.

---

## Open: structure

From the 2026-10-24 review. Each of these removes a class of bugs or maintainer time rather than
frame time.

- **Upstream is three commits ahead** — M. *Checked 2026-10-24:* the merge-base is 4e02cfe
  (2026-10-12); since then upstream has c1059f4 (the OIDN denoiser, a denoise schedule, glTF 2.1
  core loading, a faster path tracer), 75fd8cb (volume medium fixes, a precise ray offset, an NEE
  shadow-ray skip) and a CI commit. Conflicts are likely in `renderer_pathtracer.cpp` and
  `optix_denoiser.cpp`, the files most of the path-tracer items here touch. Merge before them;
  it only gets dearer.
- **The moving/still policy is split between the app and the renderer** — M. The app's
  `RtxQuality` timer, the `touch` flags on commands, `READS` / `UNORDERED` in `native.svelte.ts` and
  the `OPTIONAL` parameters sent one by one on every RTX start decide the mode; the renderer's
  frame counter decides pacing and `render.status.refining`. The firefly clamp reset, the click
  that throws away a still and the stream quality left high after RTX all come from this split. A
  typed `rtx.set` in a fork file (`fv_rtx.cpp`, modelled on `fv_lighting`: state, patch, renderer
  parameters, diff); `FvHost` switches to moving on input, a compose or an edit, refines after the
  delay, and gives the pacer a real refining signal. The app sends settings only. No merge cost.
- **`fv_host.cpp` is one Impl for everything** — M, no merge cost. About 4,100 lines and one
  `FvHost::Impl` with about 150 members. Seams: the texture-server client (`TextureCalls`,
  `cookedTexture`, `cookLater`, `fallbackTexture`), props and compose, figures and wear (load,
  install, wardrobe, dForce), import and animation, scene files (`exportGlb`, `sceneState`,
  `sceneRestore`), the lighting host, and the pumps and input. A private `fv_host_impl.hpp` and one
  file per seam that registers its own commands, as `FvView` does. After `rtx.set`, so it lands in
  its own file.
- **Smaller:** `Settings.exposure` duplicates `lighting.raster.exposure` (`app.svelte.ts`); the
  viewport has no `devicePixelRatio` listener, so moving to a monitor of another scale keeps the old
  frame size; the stream `<img>` has no error handler and reconnects only when the renderer's
  address changes.

---

## Done

Measured on 4 cores unless noted; details are in the commit messages. Only entries whose code is
still in use are kept.

| Item | What changed | Measured |
|---|---|---|
| Shadow rays stop at the first opaque hit | `TraceShadow` traces with `RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH` in the ray-query, SER and non-SER paths: a `FORCE_OPAQUE` instance ends traversal where it is met instead of after a search for the closest. The non-SER path also skips closest-hit and reads `ShadowPayload::missed`, set in `rmissShadow`; `rchitShadow` and its stage are gone. Any-hit transmission through glass and skin is unchanged, and any committed hit already meant fully blocked, so the image should not change | The renderer and both path tracer variants compile. Not measured, not seen running |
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

---

## Checked and rejected

| Candidate | Why not |
|---|---|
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
| `max-age` / ETag on thumbnails | The webview already reuses loaded images within a session. Root ids (`r0`, `r1`…) follow mount order, so a persisted cache could show another folder's image after a restart. |
| win32job / process-wrap | The job object code is about 25 correct lines. |
| notify (file watching) | A refresh flag already exists. |
| Debounce helpers, tauri-plugin-store, chrono | A few lines each, already correct. |
| nvJPEG / NVENC for throughput | libjpeg-turbo already reaches 4K at the render rate. Reopened for latency: see "JPEG encoding costs about a frame at 4K". |
| Keeping DLSS history across a refine still | The reset after a still is the measured fix in Done ("Reset DLSS history after a missed frame"): without it the old seam is doubled and a screen-space grid sits on the ball. |
