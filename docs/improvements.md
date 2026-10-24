# Improvements: open, done, rejected

> **Since the P7 cutover (2026-10-24, [native-scene.md](native-scene.md))** the three.js viewer, the
> web path tracer, the RTX bridge and `pnpm bench` are deleted. Entries about them are history; the
> renderer-side entries (materials, DLSS, OptiX, the texture cooker) still apply to the native scene.

The backlog for loading speed, the real-time viewer, RTX mode and image quality: places where a
library, a built-in feature or a rewrite would beat the current code, and upgrades that would
improve the experience; what has been done and measured; what was looked at and turned down. First
written 2026-10-20, updated 2026-10-23. An entry marked *Checked* was verified against the code on
that date; one marked *Not verified* describes a run-time effect nobody has measured (the
development machine has no NVIDIA GPU, so DLSS and OptiX behaviour is read, not seen). Code is referenced by symbol; the code is
the source of truth. `pnpm bench` (`bench/README.md`) measures loads, slider drags and the RTX
renderer, and A/Bs git refs. `pnpm bench --save` / `--check` turn it into a regression gate (times
with noise margins, exact bytes and counts, pixel-compared images).

Effort: **S** = hours, **M** = a day or two, **L** = multi-day.

---

## Open: upgrades

From the 2026-10-22 review, by what the user would notice. Costs are estimates from reading the
code until the benchmark measures them.

### Biggest wins

| What the user feels | Cause | Fix | Effort |
|---|---|---|---|
| New clothes stall for seconds even when their textures are already cooked | `texserve.rs` serves from 16 workers, and each blocks for a whole cook in `TexCache::cooked` (including the wait for a slot): with more than 16 uncooked maps, cache hits queue behind cooks | Answer hits before taking a cook slot, or give cooks a pool of their own and keep the workers for hits | M |
| Presets that change images, and the skin-mode toggle, reload RTX | New material objects (`Wardrobe.applyPreset`, `makeSkin`) with other images mean a full re-export (a preset that only changes numbers no longer does: see Done) | An `add_texture` op (append an image and run `syncTextureTail`), then `set_material` with texture indices under the old ids. Skin mode differs in factors and maps already loaded, so `set_material` alone | M |
| Starting RTX is slow every time | The embedded SPIR-V is the primary shader at startup (DLSS off, guide shader on), and the app turns DLSS on at once (`pushAll`), so the first frame recompiles from file. Measured on one start: Vulkan context 1.45 s, onAttach 0.7 s, scene load and acceleration structures 1.45 s, the HDR loaded twice ~0.6 s, Slang from file 0.96 s, RTX pipeline creation on a cache miss 2.29 s. Export, the HDR write and launch still run one after another. *Checked:* `start()` exports, writes the HDR, starts the process, then sends the DLSS settings. The export also asks the texture cache for its own variants of the maps (green-flipped normals, roughness packed as metallic-roughness: `CookOps`), which the viewer never requested, so the first start cooks a second copy. Plain normal maps no longer do (see Done: RTX normal maps without a second cook); bump-derived normals, alpha merges, makeup bakes and metallic-roughness still do | The shader and pipeline caches are done (see Done). Still open: launch the process (empty, or on the HDR alone) while the scene exports and hand it the GLB through `scenefile`, and the other steps in "Model load and RTX start time" below. Cook the export's variants in the background once the figure is shown, at idle priority: it spends cook time and disk on people who never use RTX | S–M |

### Bugs found

None open. The ones found in the 2026-10-22 review are fixed (see Done).

### Model load and RTX start time

The two waits users notice most: opening a figure, and the RTX view coming up. Every item here was found by reading the code on 2026-10-22, and the order of the steps is *Checked*. None of the gains are measured, so measure first, then do the small items, then the larger ones.

**Measure first** — S.
- **`pnpm bench` doesn't cover the real load.** It calls `loadModel` directly, so it never runs the add-ons or `getLibrary`. Its mock also cooks 4 maps at a time, where `MAX_COOKS` is 8, weighted by image size.
- **The RTX export has never been broken down.** `exportGlb` logs one total. Time its stages too: `texturesSettled`, preparing materials, `GLTFExporter.parseAsync`, and the `write_file` call.

**Model load** (path: `getLibrary` → `loadDson` in `loaders/dson/figure.ts` → `setModel` → add-ons)
- **Character morphs wait for every mesh** — S. The scene's non-zero dials (`applied`) are known as soon as the `.duf` parses. Their files are only requested in the "scene morphs" stage, after "build nodes", which waits on every mesh's geometry and skin jobs. The Morphs-folder listing (`listFiles`) waits for "build nodes" too, though `figureFiles` is known once `defs` resolve. Start both right after the parse, so the parse workers handle the morph files while meshes build. The gain grows with the dial count: 41 in the bench fixture, often hundreds in real characters.
- **The first load of a session waits for the texture index** — S. `getLibrary` awaits `indexImages` over Runtime/Textures before reading any file: 380–420 ms cold for 45k images (Done table). The index is only a fallback for textures that aren't where the file says. Start it without awaiting it, and make fallback lookups await the promise.
- **Pipelines are built in the first frame** — S. Nothing in `src/` calls `compileAsync`, so every material's pipeline is built during the first render (the `timeShown` comment says so). `await renderer.compileAsync(model.root, camera, scene)` before `setModel` would build them while the old model is still on screen. The gain on a real GPU is unknown; SwiftShader overstates it.
- **UV sets and texture requests start one step late** — S. The up-front prefetch in `buildMeshes` covers `node.url` and the geometry URLs only. Two kinds of file load only after the geometry file parses, and `buildGeometry` waits for them: the `uv_set` files the scene's materials name (character presets switch UV sets) and `default_uv_set`. Materials are resolved, which starts texture fetches and cooks, only after `await build`, behind the single mesh worker. Prefetch the materials' `uv_set` and `url` files, without recording 404s in `store.missing`, and resolve materials before awaiting the geometry.
- **A cold texture cache cooks the whole chain before the first 1K reply** — M, first load of new content only. `texcache.rs` (`cook` / `cooked`) decodes the source and BC7-encodes every mip level, the 4K base included, before `read_levels` trims the reply to the requested 1K (`QUICK_EDGE`, `TextureStreamer.ts`). Normal maps encode with BC7 `basic`, about 10× `ultra_fast` (Done table). Cook and serve the levels up to 1K first as a small entry, finish the chain in the background, and let colour maps go ahead of normal maps for cook slots. The bench's `cold` scenario shows it.
- **Morph formula chains resolve one level at a time** — M. A file a formula needs is found only when the driver runs (`MorphSet.ensureLoaded`, `runDriver`, `FigureDriver.run`): once every file in flight has landed, or after `DRIVER_DELAY_MS`. Each level (dial → controller → body morphs → their formulas) costs a fetch, a parse and a `targets` round trip. When `graph.addDoc` takes a document, prefetch the files its outputs name, parse only. The risk is parsing files that end up unused.
- **One mesh worker for everything** — M–L. `workers/mesh.ts` runs `build` for every mesh (body, eyes, lashes, hair, clothing), `skin`, `targets` for every morph file, and follow bindings (the `bind` job, `follow.ts`), all in one queue. At the default `subdivision: 0` each build is only seam splitting and normal welding; with SubD on it is much heavier. Use a pool, each mesh pinned to one worker by its `meshKey`, and an item's `bind` on its body's worker.
- **Add-ons and a scene's items go on one at a time** — M. `wearPostLoadAddons` and `applyScene` wear each item with a full `loadModel` in turn (a `for … await wardrobe.wear` loop). This runs after `setModel`, so it delays the finished figure, not the first frame. Build the items in parallel and attach them in order. Set a scene's dials before its items, which are otherwise fitted twice.
- **Cross-generation fitting on the main thread** — M. The base-to-target `bindToSurface` (every transferred source-base vertex onto the figure cage) is cached per figure pair — source generation, gender, figure cage and transferred base — so a second mesh, and a later wear of that generation and gender, does not search again. `shapeCorrection` still binds each garment mesh to the base, and `fit.ts:collide` still binds each mesh to the body. Those two stay on the main thread; moving them to a mesh worker is still open.
- **Two figures in memory at the switch** — S–M. The old model is disposed in `setModel`, after the new one is built. The mesh worker's subdivision state is freed only by its `FinalizationRegistry`, and the store's cached documents keep their bulk tables. Release the worker state in `disposeObject`, and drop the tables from cached documents once used.
- *Checked, fine as is:* DSON parsing is pooled and its tables transferred. `.dsf` documents are cached across loads (LRU), and the Morphs listing for 2 min. Morphs and joint correctives are lazy, and correctives are not awaited during a load. The arrays copied to the worker for `targets` are small. Scene `.duf` text is parsed on the main thread by design (`rows.ts`).

**RTX start** (`RtxState.start` in `rtx.svelte.ts`). Every step waits for the one before:
1. `exportGlb`: `texturesSettled`, then material stand-ins and the export's texture variants, then `GLTFExporter`, then `write_file`.
2. `hdrPath` encodes and writes the HDR.
3. `rtx_start` spawns the process. The renderer loads the scene and HDR synchronously in `main.cpp`, before `app.run()`.
4. The host polls MCP every 150 ms until it answers.
5. `pushAll` makes three or more `rtx_set` calls in sequence. The first turns DLSS on, which switches the path tracer's shader and pipeline on the first frame.

Measured times for the renderer's part are in the "Starting RTX is slow" row above.
- **Pass the start-up settings on the command line** — S. `rtx_start` already takes extra `args`, and every renderer setting is also a flag (its settings registry feeds the command line). Starting with `dlssEnable`, `ptSamples`, `dlssPreset`, `ptVolumeDiffuseExit` and the rest set skips the DLSS-off-to-on switch on the first frame and most of `pushAll`'s calls. *Not verified:* whether an older build refuses an unknown flag, where today's `pushAll` sends optional parameters on their own so it can skip them.
- **Start the renderer during the export** — S–M. Device creation and onAttach (about 2 s) don't depend on the scene, so they can overlap the export; the scene then goes in through `scenefile`. The renderer needs a "start with no scene" option first: an empty `--scenefile` falls back to `shader_ball.gltf`.
- **A warm renderer** — M. Start an idle renderer in the background once a figure is shown, so the RTX button costs only the export and the scene load. It holds VRAM and a process for people who never use RTX, so make it a setting, off by default until the gain is measured.
- **The export waits on things the renderer doesn't need** — S to check, M to change. `texturesSettled` waits for every texture the viewer is loading, but a streamed map goes to the renderer as its cache entry, by path. On a first start the export also cooks variants the viewer never asked for (alpha merges, makeup bakes, metallic-roughness: the "Starting RTX is slow" row), which wait on texserve's 16 workers (the first row above). Wait only for the textures that go out as pixels.

### Real-time viewer

- **Path trace mode rebuilds during a drag** — M–L. Each pause runs `PathTrace.setScene` (a new
  tracer, every BVH again) and the view falls back to raster meanwhile. Rebuild at drag end, and
  refit (see `MeshBVH.refit()` below).

### RTX mode

- **OptiX denoises every frame at interval 1** — S. The still view sends `optixAutoDenoiseInterval: 1`
  (`rtx.svelte.ts`), and `OptiXDenoiser` runs `denoiseOneShot` on every frame at that value, which
  begins with `vkQueueWaitIdle` and ends with a CUDA stream sync, so the GPU idles on the denoiser
  instead of tracing. *Checked.* It now matters more: the stream no longer sleeps to 60 fps while a
  still refines (`FrameStream`, see Done), so with interval 1 the loop is denoiser-bound. The
  interval is a fixed number, so a growing one has to come from the renderer: denoise at frames
  1, 2, 4, 8… up to the configured interval, a pure function that is easy to test. Leave the cap and the
  per-frame denoise alone while orbiting (one sample with Ray Reconstruction is the interactive mode).
  *Not verified:* the gain on a real GPU. Each denoise also blocks four times; see "OptiX blocks
  four times per denoise" below.
- **Adding an item rebuilds every acceleration structure** — M, a few days. `eMergeAppend`
  re-creates every vertex buffer and BLAS (*Checked:* `SceneGpu::rebuild` destroys the animation and
  RTX resources first, for every mode). Existing render-primitive ids are stable across a
  merge, so an incremental mode can build buffers and BLAS for the new primitives only (skin and
  morph buffers in `AnimationVk` too), rebuild the TLAS and skip the live-vertex restore.
- **Items taken off stay in the renderer** — M. Hidden until the next full export. The next
  `vk_gltf_add_scene` rebuilds anyway, so it could delete them (`remove: [ids]`) at no extra cost.
- **Stream latency** — see "RTX frame time and stream latency" below.
- **Every texture staged at once on load** — M. `createTextureImages` decodes every image,
  then stages all of them into one command buffer; submit in batches of a few hundred MB.

### RTX frame time and stream latency

The renderer's frame path from a read-through on 2026-10-22, at the submodule's commit 3c91532. The items cover host work, the path tracer, denoising and the stream to the webview. Behaviour marked *Checked* was confirmed in the code. No gain is measured, since the development machine has no NVIDIA GPU. The shader items need a profiler (Nsight) to rank, so take one capture of an orbiting figure first.

Estimated by adding up the stages: at 4K and 60 fps, a camera move reaches the webview in about 100–120 ms, against a floor of about 45 ms. Roughly: the MCP wait ~8, the readback harvest ~33, the copy ~4, the encoder queue 0–18, encoding ~18, the next MJPEG boundary ~17, decode and vsync ~18.

**Latency: the view following the mouse**
- **The MJPEG boundary comes before each frame** — S. *Checked:* `/stream` (`FrameStream::Impl::serve`) writes `--frame`, the headers and the JPEG, then `\r\n`. If Chromium and WebKit end a part only when the next boundary arrives, ignoring `Content-Length`, every frame shows one frame late. The last frame of a move, and the 4:4:4 re-send of a still, would then wait until something else changes. Send the boundary once on connect, then after each frame. *Not verified:* the browsers' behaviour. Stream one distinctive frame and see whether it appears.
- **Readbacks are collected two frames late** — S–M, ~20 ms. *Checked:* `FrameStream::onRender` harvests a ring slot only when `getFrameCycleIndex()` comes round to it again, two frames later with two frames in flight. The GPU has long finished by then. It also memcpys 33 MB (4K RGBA) on the application thread. Have the encoder thread wait on the frame's timeline value (`vkWaitSemaphores`) and read the mapped buffer directly, with three or more slots and an "owned by the encoder" flag.
- **The encoder keeps the oldest waiting frame** — S. *Checked:* `harvest` returns when `rawReady` is set, dropping the new frame and keeping the stale one. At 4K, encoding (~18 ms) is slower than a frame, so the frame that waits should be the newest.
- **JPEG encoding costs about a frame at 4K** — S to M. `encodeLoop` is one thread running `tj3Compress8` from RGBX. Options, cheapest first:
  - A lower `streamQuality` while moving (app side).
  - RGB to YUV 4:2:0 on the GPU and `tj3CompressFromYUVPlanes8`. The readback drops from 33 to 12 MB.
  - Strips encoded in parallel, joined with restart markers.
  - nvJPEG through the existing CUDA interop, with no readback at all.

  The "nvJPEG / NVENC" rejection below was about throughput; the case here is latency. NVENC into WebCodecs over a WebSocket (M) stays an option, but it is 4:2:0 only (keep JPEG 4:4:4 for stills), and WebKitGTK has no WebCodecs.
- **"Half size while moving" must not go through `/size`** — S. *Checked:* `nvapp::Application::applyHeadlessResize` (nvpro_core2) calls `vkDeviceWaitIdle`, and `PathTracer::onResize` → `updateSizeRr` recreates the DLSS feature (`deinit`, `vkQueueWaitIdle`, `cmdInit`) and resets its history. It also rebuilds the OptiX targets, the G-buffers and the readback ring. Instead, blit the tonemapped image to a half-size image inside `FrameStream` and read that back.
- **Camera changes are taken before the GPU wait** — S, in `nvpro_core2`. MCP drains in `nvmcp::Element::onUpdate`, before `waitForFrameCompletion`, so a GPU-bound frame renders a camera up to a frame old. In headless, drain in `onPreRender`.
- **Three socket writes per frame, with Nagle on** — S. `FrameStream` never calls `set_tcp_nodelay`. Turn it on, and build the head, JPEG and tail as one shared buffer so each client gets one write. Little gain is likely on loopback.

**GPU cost per frame**
- **Shadow rays don't stop at the first opaque hit** — S. *Checked:* `TraceShadow` uses `RAY_FLAG_NONE` in both the ray-tracing and the ray-query paths (`raytracer_interface.h.slang`). Any opaque hit already means shadow, so add `RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH`. In the non-SER path, add `SKIP_CLOSEST_HIT` too, and record the miss in the miss shader.
- **Skin runs any-hit on every ray** — S–M. *Checked:* `getInstanceFlag` (`gltf_scene_rtx.cpp`) sets `FORCE_OPAQUE` only when transmission and diffuse transmission are both 0 and the alpha mode is `OPAQUE`. DAZ skin has diffuse transmission, so `rahitMain` runs for every skin candidate on camera, bounce and volume-walk rays, only to return 1 for an opaque alpha mode. No any-hit reads diffuse transmission. Transmission matters only to `rahitShadow`, and there scatter strength cancels it (`tFactor *= 1 - scatterStrength`). Decide opacity from what changes shadows (alpha, transmission × (1 − scatter), the shadow-transmission flag), and refresh the instance flags when those change.
- **Every texture is sampled at mip 0, on every bounce** — S. *Checked:* `texGradScale` defaults to 0, and the app doesn't send `ptTexGradScale`. So `getTexture` takes `SampleLevel(…, 0)`, and each incoherent bounce hit fetches 6–12 full-size 4K maps. Keep the camera ray sharp for Ray Reconstruction, and use the ray-cone footprint, or a fixed mip bias, from the second hit on.
- **BLAS refits run one at a time** — S. *Checked:* `SceneRtx::updateBottomLevelAS` makes one `cmdUpdateAccelerationStructure` per primitive, all on `m_blasScratchBuffer.address`, with a barrier after each. A figure has 30–80 primitives. One batched build call, each primitive at its own scratch offset, with one barrier, lets them overlap. The scratch buffer already holds the sum of the scratch sizes.
- **Every reconcile re-skins and refits everything** — M. *Checked:* `updateBottomLevelAS(cmd, scene)` refits every morph primitive and then every skin task, so a primitive that is both is refit twice. `dispatchAnimation` likewise skins and morphs everything. Several things request a reconcile:
  - Any `set_node` in a skinned scene (`opSetNode`), including a prop or the figure root, which leaves the skinned result unchanged.
  - A `set_vertices` on a deforming primitive.
  - `set_skin` and `set_morph_weights`.
  - Every animation frame.

  Skip a task whose joint matrices and morph weights match the last ones uploaded, have `set_vertices` mark only its own primitive, and dedupe the two lists.
- **Opacity micromaps only from pre-baked files** — M as an export step, L as a GPU baker. `SceneOmm` reads `EXT_mesh_opacity_micromap` from the glTF, and there is no baker here, so hair pays the full any-hit (index, UV and vertex-colour fetches and a mip-0 alpha sample in `getOpacity`) on every card layer. The alpha test (`u < opacity` with `u < 1`) matches micromap states exactly at texels of 0 and 1. A 4-state bake, from mip 0 × base-colour factor × vertex alpha with the texture transform applied, is likely the biggest hair win, most of all for self-shadow rays through many layers. The states are barycentric, so skinning keeps them. *Not verified:* the refit path with micromaps. The `eOpacityMicromap` visualization shows the coverage.
- **`ptOptimalShader` is off by default** — S. Iridescence, dispersion, retroreflection, spec-gloss and unlit stay compiled in; the BSDF relies on constants folding away, and retroreflection inlines the BSDF core a second time. Turn it on and compare register counts and occupancy.
- **Deforming BLASes are only ever refit** — S–M. They are built in the load pose and afterwards refit only (UPDATE). A pose far from it (A-pose to sitting) inflates the boxes and slows every later trace, stills included. Once a pose settles, or every K refits, rebuild them in place with `PREFER_FAST_TRACE`, batched as above.
- **SER reorders without a hint** — S. `ReorderThread(hitObj)` runs with one hit group for all geometry, so the sort is only hit versus miss. Pass a material class (hair, skin, eye, other, plus inside or not) from `renderNodes[…].materialID` as the hint.
- **Too much state is live across `TraceRay`** — M. `PathTracerState` carries the DLSS guide scratch through every bounce, though all but `specularHitDist` is final at the first hit. `ePtScatterAsThin` is a push-constant flag, so the interactive variant still contains the volume walk. Write the guides at the first hit, and make the flag a specialization constant.
- **Smaller items:**
  - With the camera moving, `ePtFirstFrame` is set every frame, so `traceSelectionRay` adds a camera ray per pixel. Reuse the path's first hit instead.
  - In still mode, the SSS walk builds `getHitState` before it knows whether a scatter comes first. Sample the free-flight distance first, and trace with that as `TMax`.
  - `maxPipelineRayRecursionDepth` is 2 where 1 would do.
  - The last bounce still runs `bsdfSample`.
  - The light/environment choice is a fixed 50/50 whatever the sun's power.
  - `NO_DUPLICATE_ANY_HIT_INVOCATION` is set on all geometry; low confidence that it costs.

**Work done when nothing changes, and stalls**
- **Up to 499 unpaced frames after every interaction** — S. *Checked:* `isRefiningStill()` is `frameCount >= 1 && frameCount < maxFrames`. `maxFrames` defaults to 500, and headless runs don't load the .ini. Each pause runs the rest as fast as the GPU allows, in DLSS mode too, where Ray Reconstruction stops improving after a few dozen frames and only one frame per period is copied out. Don't count DLSS frames as refining, or cap them. Once the frames run out, sleep on a condition variable that an MCP call, a client or a resize wakes.
- **An idle view still copies 33 MB 60 times a second** — S. `tonemap()`, the copy, the memcpy and a full `memcmp` run on an identical image. That's ~40% of a core and ~4 GB/s of memory traffic beside the webview. The renderer should expose a counter that changes only when the image does. `FrameStream` skips the copy while it is unchanged, and re-encodes its last frame for the 4:4:4 re-send.
- **Headless builds the whole ImGui UI every frame** — S–M. `onUIRender` calls `renderUI()` unless benchmarking, and `main.cpp` adds the logger, GPU monitor and profiler elements. Estimated 0.5–3 ms of CPU per frame, more during refine bursts. First move the state wiring that lives in `renderUI` (the selection callback, `m_agentic.tick()`).
- **Switching between moving and still stalls the queue** — S–M. Toggling `dlssEnable` changes `makeVariantKey`, so `PathTracer::prepareFrame` runs `vkQueueWaitIdle` and restores the cached variant on the first frame of every drag and every still. A cache miss compiles synchronously. Key the variant on whether the Ray Reconstruction feature exists, since the runtime flag already gates it.
- **OptiX blocks four times per denoise** — M (extends "OptiX denoises every frame" above). `denoiseOneShot` does four blocking waits:
  - `vkQueueWaitIdle`.
  - A submit-and-wait for the image-to-buffer copy.
  - `cudaStreamSynchronize`.
  - A submit-and-wait for the copy back.

  It denoises the previous frame's accumulation, its buffers are float4 (~530 MB of copies at 4K), and it logs a line every frame. `vk_cuda` already has the semaphore helpers to make it asynchronous (copy in the frame's command buffer; CUDA waits, denoises and signals). Use half4 buffers, and drop the log line.
- **`set_vertices` uploads whole buffers** — S. A sparse edit patches the CPU copy, then stages the full primitive (`updateBaseGeometry`, or `appendBuffer` from offset 0): 12 MB for a 500k-vertex body with normals. Upload the dirty range only, and skip unchanged normals.
- **Editable sessions never compact** — M, mostly memory. `--stream` implies editable, so every BLAS gets `ALLOW_UPDATE`, none is compacted, and the full build scratch stays allocated. Choose flags per primitive, and compact those that don't deform.
- *Checked, fine as is:*
  - Staging uses `nvvk::FrameUploader`. Idle frames upload nothing. The TLAS is updated rather than rebuilt, with partial instance uploads.
  - The steady-state frame and the MCP edit ops have no queue or device waits.
  - Path tracer descriptors are push descriptors.
  - Gizmos and grid are skipped in headless.
  - Payloads are 6–7 dwords. One shadow ray per bounce, and alias-table light sampling.
  - Russian roulette starts at depth 3.
  - The readback buffer is host-cached.
  - Clients share one JPEG and skip to the newest.
  - Unchanged frames aren't re-sent.
  - DLSS makes no extra copies, and its feature survives `dlssEnable` toggles.

### RTX image quality

Ideas for what the RTX view looks like. Each was read against the code on 2026-10-22; none could be
seen running (no NVIDIA GPU here), so the visual claims are *Not verified*. Roughly by value for effort.

- **Opacity micromaps for hair and lashes** — M–L. The hash (see Done) holds the edge still while
  Ray Reconstruction denoises. A micromap would skip the any-hit: the renderer reads
  `EXT_mesh_opacity_micromap` from the file (`gltf_scene_omm.cpp`) but does not bake one, so the
  export (or a bake step) would have to produce them from the alpha map. Only micro-triangles of
  unknown opacity still reach the any-hit, which is cheaper, but a soft alpha ramp is mostly
  unknown, and the hardware must support the extension.
- **Tangents that follow a shape dial** — M, in the renderer. *Checked, with a correction:* the
  export carries no tangents (`toGltf` writes normal maps "for a mesh without tangents"); the
  renderer generates them at load (`simpleCreateTangents`, `gltf_scene.cpp`). Skinning and morph
  targets transform them (`skinning.comp.slang`, `morph.comp.slang`), but a dial arrives as
  `set_vertices`, whose `VertexUpload` holds positions and optional normals only, so the tangents
  stay those of the loaded shape. Recompute them for the changed vertices and their triangles
  from UVs when a sparse or whole upload is applied (CPU for a sparse edit, a small compute pass for
  a whole one). The effect grows with how far the surface turns from the loaded shape, so a big
  proportion change shows it most, in normal-mapped detail and in hair anisotropy.

### Library and installer

- **The DAZ library is rescanned on every launch** — M. The scan isn't kept, and `getLibrary`
  re-runs `index_images` on Runtime/Textures each session. Save the scan per root, show it at
  once and rescan in the background.
- **The installer** — M. No cancel (`extract` blocks on the extractor), progress is the last line
  only, and no free-space check while nested archives stage at two to three times the bundle.
- **The texture cache's size and place** — S. `set_cap` is never called (20 GB always), and the
  cache sits under app-local data on the system drive.

### Features that would add the most value

- **Undo / redo** for morph, pose, material and visibility edits; nothing exists yet. The edit bus
  (`state/edits.ts`) already reports every change.
- **Cancel and real progress** for loads and installs (the `LoadTimer` stages exist).
- **Save a converged RTX image at a chosen size**; turntables and image sequences on the same loop,
  and a convergence bar from the frame count.
- **Morph usability:** favourites, recently changed dials, and a list that keeps its state.
- **Posing:** mirror left ↔ right, and click the body to select a bone.
- **Library:** several DAZ content folders, filtering by asset type, recent and favourite items.

---

## Open: worth investigating

Roughly by expected value. Figures here are estimates until measured.

### Dual-quaternion skinning, more than four influences — M–L
- **Where:** `src/lib/loaders/dson/skin.ts`.
- **Now:** it keeps the four strongest weights, skins linearly, and approximates TriAx weights. Genesis 8/9 default to blended DQ/linear.
- **Option:** a custom TSL skinning node with a second index/weight pair; no library exists. The pose bake (`workers/bake.ts`) and picking would need the same arithmetic.
- **Benefit:** fixes the twisting collapse at shoulders and forearms.

### Archive extraction fallback — S / L
- **Where:** `extract` in `src-tauri/src/installer.rs`.
- **Now:** one extractor is chosen for good (Windows `tar.exe` over 7-Zip), with no fallback to the other.
- **S:** retry with 7-Zip when bsdtar fails. Older Windows 10 `tar.exe` builds may not read LZMA `.7z` archives (not verified).
- **L:** extract in-process with `zip` + `sevenz-rust2` + `unrar`, for per-entry progress and no dependence on installed tools. That's three crates, `unrar` is C++ under its own licence, and nested archives still need staging.

### DAZ Studio instances — M, needs a sample scene
- **Where:** the node loop in `loadDson` (`loaders/dson/figure.ts`).
- **Now:** a node instance (Create › New Node Instance) or an instance group (UltraScatter and similar scatter tools) has no geometry of its own, so it loads as an empty group. The loader warns, naming the missing nodes (`isDazInstance`).
- **Option:** build each instance group as one `InstancedMesh` per target mesh. It is one node in the scene tree either way, so the per-copy editing that rules instancing out for ordinary props doesn't arise. The web path tracer reads `InstancedMesh`, and the RTX export writes `EXT_mesh_gpu_instancing`, which the renderer reads.
- **First:** a scene saved from DAZ Studio with a node instance and an instance group. The field names come from the Diffeomorphic Blender importer: an "Instance Target" node channel, an "Instance Mode" (the node, or the node and its children), and `instance_items` with per-item transforms. Whether an instance's transform replaces the target's or composes with it is unverified.

### Bulk data between the app and the RTX renderer — S each, M for the GLB
- **Why base64 dial edits were slow** (*Checked*, see Done: a dial reaches the RTX view in ~0.2 s). Before `/blob`, a full-body dial's vertex data was handled as text about half a dozen times across three processes:
  1. The webview encoded it as base64.
  2. Tauri JSON-serialized the args for IPC.
  3. `rtx_call` parsed them into a `serde_json::Value`.
  4. `mcp_post` serialized that back to a string (`body.to_string()`).
  5. cpp-mcp parsed the request.
  6. nvmcp's `register_tool` handler (`element_mcp.cpp`) serialized the arguments again (`arguments.dump()`).
  7. The tool parsed them once more and decoded the base64.

  That's four JSON parses and three serializations of a multi-MB string. `RtxSync.flush` keeps one call in flight, so at ~500 ms a call each edit waited behind the one before. Steps 2–6 were measured together (430–510 ms). How that splits between the IPC hop and the parses is *not verified*.
- **The rule:** bulk bytes go straight from the webview to the renderer, raw. Control messages (camera, parameters, small edits) can stay JSON over MCP, where they are cheap. Two requests (`/blob`, then a small call) look roundabout, but the bytes take the shortest route, the tool stays an ordinary MCP tool, and base64 remains the fallback.
- **Candidates, by expected payoff:**
  - **Scene and part GLBs** (M). `exportGlb` and `flushAdds` go through `write_file` (Tauri IPC) to a disk file, and the renderer then reads that file back for `scenefile` / `vk_gltf_add_scene`. Exports reach 128–378 MB when maps are embedded. The IPC body is already raw, so only copies and disk time would be saved. Time `write()` next to the export's log line before building anything. To settle first:
    - The renderer treats an unchanged path as the same scene.
    - Texture reuse keys on path and mtime.
    - A glTF loaded from memory needs a base directory for relative URIs.
    - One such GLB would take most of `BlobStore`'s cap.
    - The on-disk export is useful for reproducing bugs.

    This fits the open "Starting RTX is slow" item (launch the renderer while the export runs).
  - **Camera pushes** (S to measure). `pushCamera` → `rtx_set` crosses Tauri, `spawn_blocking`, MCP and the application thread, one push at a time. The payload is tiny, so a blob doesn't help, but a direct route to the stream server would skip a hop. Extend the latency trace (`trace.ts`) to camera moves first. Only add a direct route if the IPC and MCP hops are a large share.
  - **The next stage of the dial path** (S to measure). The upload is now the largest stage (51–170 ms for a few MB), which is slow for localhost. Split the trace around the `fetch` before guessing. If the bytes themselves dominate, send fewer: the renderer could recompute normals on the GPU, as `NORMALS_LIMIT` already does without them for huge morphs.
  - **nvmcp re-serializes every tool's arguments** (S, in `nvpro_core2`). Passing the parsed `mcp::json` to handlers would remove step 6 and the parse in step 7 for every tool. This is a general win, not just for this tool.
  - **Smaller cleanups:**
    - `skinOp` (`sync.ts`) calls `base64` itself, so `encode()` never sees its array. It's ~11 KB, under the threshold either way.
    - `/stats` and `/size` go through the `rtx_stream_get` command when the webview can `fetch` the stream port directly, as `uploadBlob` does.
  - **Not worth it:** the HDR write (rare, already raw) and worker messages (`workers/rpc.ts` already transfers buffers).
- **Simpler shape, if `/blob` grows:** one binary `/edit` route (a JSON header plus raw arrays in one request) would drop the blob ids, the eviction and the take-once bookkeeping. The cost is an edit entry point outside MCP, which would need the same application-thread handoff.

### Follow-ups left by finished work
- **One tangent basis for raster too** — M. The path tracer and RTX already agree; raster builds a per-pixel frame from screen derivatives. Unifying means tangents on the live geometry, made in the mesh worker and kept current by the normal welder under CPU morphs. It also means keeping them out of the RTX export or checking its green-flip convention (`toGltf` writes normal maps "for a mesh without tangents"). The bases differ little on dense SubD figures and most on coarse meshes and mirrored UVs, so compare on real content first. MikkTSpace only if DAZ's basis turns out to be MikkTSpace.
- **GPU ID-buffer picking** — M–L, only when needed. A click on Genesis 9 with a coat takes 45–55 ms. Revisit if hover highlighting or surface tools need many picks per pose, or a figure with hair takes over 100 ms. An ID buffer's cost doesn't grow with triangle count, and it would stop alpha-cut hair cards from being picked through.
- **Bounded protocol reads for HDDs** — untested. `protocol::handle` runs on tokio's blocking pool, which allows 512 threads; fewer parallel reads would need a limit of our own.
- **Verbatim paths sent to the frontend** — edge case. `dunce` keeps the `\\?\` prefix where stripping it would break a path, but `samples_dir`, `assets_dir` and `cached_texture_path` replace `\` with `/`, which a verbatim path doesn't allow. Those folders don't hit the cases that keep the prefix.
- **Measure the RTX texture reuse on the figure** — S. `reloadFullMs` before and after, on a machine whose browser has a WebGPU adapter (`pnpm bench --rtx`), or by replaying two consecutive exports from the app's `rtx` cache folder through the old and new renderer.
- **RTX exports that embed every map** — S to check. The 2026-10-22 exports of Mirel carry no `KHR_texture_basisu`: all 22–35 maps went out as JPEG/PNG inside the GLB (128–378 MB). A map is referenced by path only when it is streamed (`textureCache` on and a BC-capable WebGPU adapter), so these were probably automated runs in a browser without BC. Embedded maps are re-encoded on every export and can't be kept across a reload; if an app session ever exports like this, find out why the maps were not streamed.
- **BC5 for normal maps** — M. A little better than BC7 `basic` (2.1° / 28° against 2.8° / 31°), at the same size and a fraction of the cook time. But BC5 stores two channels, so the raster normal-map node, the web path tracer, the RTX renderer's shaders and the GLB export would each have to rebuild z.

---

## Done

Measured on 4 cores unless noted; details are in the commit messages.

| Item | What changed | Measured |
|---|---|---|
| An idle viewer stops drawing, and skips the scene walk | `shouldDraw` no longer draws a frame every second while the view is idle. A texture that arrives without the cache, misses it, or is replaced by `downsizeTextures`, calls `notifyTextureChanged`, and that calls `requestRender`, as a streamed swap already did. The 250 ms wake stays: it retries a failed fetch, keeps the idle stats moving and notices the path-tracer atlas. `tick` still plans on that wake (an in-flight fetch, a retry, a budget change). `measure` walks only when the camera matrix, the projection, the drawing-buffer size, the tracked textures or a scene change (visibility, wear, materials — not a bone pose, and not a camera-only `requestRender`) differ from the last walk. `last` advances only when a plan ran, so a raster export does not capture before the resized buffer is measured | `test/viewer/shouldDraw.test.ts`, `test/viewer/textureStreamer.test.ts`. The power saving was not measured |
| `MeshBVH.refit()` for pose-only changes | `bakeAndBuild` keeps each tree it builds. A later bake with the same index and groups copies the posed positions onto that tree and `refit()`s it. The first bake, a worker that has not seen that topology, and any change to the index or groups still run `new MeshBVH`. Returned buffers are copies, so a refit does not rewrite a tree already sent back | `test/workers/bvhJobs.test.ts`: a second bake refits, its rays match a fresh `MeshBVH` of the posed mesh, and the first bake's hits stay on the rest pose. A changed index, and the same index with different groups, each build a new tree whose rays match a fresh build. The time saved was not measured |
| glTF / FBX morphs with normal deltas stay incremental | `MorphSet.flush` rebuilt the whole mesh on every tick when a target carried `normalDeltas`, and `REBUILD_EVERY` would upload every vertex again mid-drag. The vertices whose weight changed are rewritten from the base plus the active targets, and their normals are normalized from that sum — the same result as one `rebuild()`. The position upload stays on that range. A mesh with a normal welder (DSON, no normal deltas) still adds weight differences and still resets from the base every 400 flushes | `test/morphs/incremental.test.ts`: 500 edits of one normal-delta target, and 300 of two overlapping ones plus a position-only target, match a rebuild exactly, and every position `updateRange` stays on the moved vertices (a whole-buffer upload fails the test). The time saved on a real drag was not measured |
| `LoadTimer` reports Genesis 9 add-ons on their own | `wearPostLoadAddons` no longer passes the figure's timer through `wardrobe.wear` → `loadModel` → `loadDson`. Each add-on gets its own `LoadTimer`, so its `read file` and `build nodes` marks, and the parse time of the files that wear fetches, stay off the figure. The figure marks one `add-ons` stage, and the summary waits for that stage, so the mark is not dropped after `end()` | `test/loaders/addonTimer.test.ts` (fails without the change). The real Genesis 9 times were not re-measured |
| A dial reaches the RTX view in ~0.2 s, not ~0.65 s | A full-body dial sends nearly every vertex. As base64 inside `vk_gltf_edit` that was several MB through Tauri IPC, the renderer's MCP JSON-RPC parse and the tool's own parse, about 500 ms a call with one call in flight. Arrays of 64 KB or more are now POSTed raw from the webview to the frame stream's `/blob` (`BlobStore`, `blob_store.hpp`; taken once, oldest dropped past 512 MB) and the op names them as `{"blob": id}`, so the call stays small and a batch still lands in one frame. `set_vertices` and `set_skin` take either form; a renderer without `/blob`, or a failed post, gets base64 for the session. A latency trace (`trace.ts`, `latency_trace.hpp`) rides on morph-dial edits and logs one `[trace]` line per edit to `rtx.log` once the frame showing it is JPEG-encoded | Full-body dial on the user's figure, dial to encoded frame: before, 5 edits over a drag at 620–670 ms (430–510 in the call's transport, 75 ms renderer JSON parse); after, 15 edits at 155–300 ms (renderer parse ~1 ms). Now the largest stage is the upload itself, 51–170 ms. Felt "great" in use. `BlobStore` tests (4), `test/rtx/sync.test.ts` (2 new) |
| Motion vectors for deforming meshes | Skin, morph and `set_vertices` overwrite `vb.position` in place, and a bone pose never moves the mesh node's `objectToWorld`, so a skinned or dialled surface had camera and instance motion only, and RR smeared it while a pose, a dial or a clip moved it. `PrevPositionsVk` keeps a copy of each deforming primitive's positions (skinned, morphed, edited live, or named by a queued upload; 12 bytes a vertex). It is copied in `GltfRenderer::snapshotPrevPositions` at the start of a frame, before the interactivity tick, host uploads and the animation reconcile, and only when one of them wrote the frame before (otherwise the earlier copy still matches). On frames where a writer ran, `PathtracePushConstant::prevVertexPositions` points the path tracer at a per-primitive address table. `dlssPrevHitPos` interpolates the hit triangle's previous corners and applies the previous node transform when that moved too, on the primary guide and the clear-glass replacement surface: three reads, no rays. Copies wait for DLSS, then keep up every frame. The rasterizer is unchanged. An orbit or dolly of a posed figure was camera motion and already correct, so this does not touch the hair's shimmer in motion | The path tracer Slang (with and without the DLSS and guide variants) and the renderer compile. Not seen running yet |
| A stable alpha edge under DLSS | `stochasticOpacityU` (`pathtrace_functions.h.slang`) supplies the uniform for `rahitMain`, the ray-query trace, and both shadow paths. While `ePtUseDlss` is set it is `xxhash32` (`alphaHashU`) of the render node (so instances cut independently), the triangle and the barycentrics quantized to `ALPHA_HASH_BINS`, and the path seed is not advanced. Hashed alpha testing (Wyman and McGuire 2017) was tried and dropped: object-space cells one pixel wide, with `BLEND` alpha sampled at the pixel's mip. It made the hair frizzy and grainy when still and did not reduce its shimmer in motion. Otherwise it is `rand(seed)`, including OptiX frames while DLSS stays enabled (`USE_DLSS_SHADER` is on for those too; the runtime flag is the gate). Every test keeps a hit when the draw is below the opacity, with the draw in [0, 1) (the hash keeps its top 24 bits, `rand` is clamped below 1), so opaque and mask hits are unchanged and camera and shadow rays agree on a cell. The clear-glass guide trace (`dlssTraceSkipThinGlass`) uses the same hash instead of a half-opacity cut, so its depth and motion match the cells the color keeps. Micromaps are not baked | Mirel, RTX: the lashes hold still while orbiting, but the hair still shimmers in motion, from a cause not yet found. The path tracer Slang, including the embedded DLSS variant, compiles |
| Anisotropic hair in the RTX export | `parseDsonSurface` reads Glossy Anisotropy. At export, `assignHairStrands` (`rtx/hairAnisotropy.ts`) measures each hair material's strand direction from its cards: each triangle votes with its longest least-shared edge, in the tangent frame `simpleCreateTangents` builds, and the direction is kept when 70% of the strand length lies within 20° of it. Vertices at one position count as one, and the votes are cached per geometry. The direction is kept per viewer material and carried to a preset that replaces it (`inheritStrand`). `toGltf` writes `KHR_materials_anisotropy` a quarter turn off the strand, because the renderer roughens along the anisotropy direction and hair shine is a band across the strands. The strength makes the across-strand α Iray's, α / (1 − Glossy Anisotropy) (MDL `base::anisotropy_conversion`), weighted by the glossy layer's share of the glTF lobe (`glossyShare`), since Iray's dual lobes stay round. A GLB for other tools gets −θ (the renderer turns (cos θ, −sin θ), the spec (cos θ, sin θ)). In the fork, `createMissingTangentsForModel` also builds tangents for anisotropic materials, normal map or not. Of the 19 hair `.duf` files in the library with Iray Uber materials, 16 write Glossy Anisotropy 0 and stay round, as in Iray | Noki Veil Fringe Low Bun, RTX: all 12 hair materials measured a clean ±90° (strands along V). Along the strand, and with Glossy Anisotropy as the strength (0.75, across-strand α 0.58), the hair went matte. Across the strand at the Iray-matched 0.236 (α 0.04 → 0.093), the crown and bangs have their sheen back as streaks across the strands; judged by eye, not against an Iray render. `test/rtx/hairAnisotropy.test.ts` |
| Reset DLSS history after a missed frame | `Dlss::evaluate` sets the reset bit when the drawn frame before it did not evaluate (`Resources::drawnFrameCount`, counted where `GltfRenderer` calls the active renderer). Ray Reconstruction was resuming with the history from before such a gap. The gap here is the accumulate-mode still: the app sets `dlssEnable` false, then true on the next change, and MCP writes never called `notifyReset` (only the checkbox did). The same check covers switching renderers, a frame skipped by a pipeline compile and OptiX frames. Frames not drawn after `maxFrames` don't count, so with DLSS left on (the `dlss` refine mode) a move keeps the history. Only the checkbox frees the Ray Reconstruction G-buffer, so the app's per-still toggle doesn't recreate the feature | RTX 4080, shader ball, headless. Warm DLSS, accumulate with it off, then one frame that moves the camera and turns it back on. Without the reset the old seam is doubled and a screen-space grid sits on the ball. With it that frame is soft and the grid is gone: mean difference 6.3/255, 22% of pixels differ by more than 10. The same move with DLSS left on matches to 0.005/255. Measured with the first version, which reset on the rising `dlssEnable` edge; the missed-frame check resets on the same frame of that test but was not measured again |
| RTX shader and pipeline caches | The from-file path tracer SPIR-V is stored under `--cacheDir` (`<app cache>/rtx/cache/shaders`, keyed by the compiler options, the shader search paths, this executable, and the Slang build; a compile is not stored when one of its sources was written within 2 s of its start) and reused while those sources' size and mtime match. A forced reload (`vk_gltf_reload_shaders`, Ctrl+Shift+R) compiles from source anyway, and the folder keeps the 32 most recently used variants. The Vulkan pipeline cache is written there as soon as a pipeline misses, through a temporary file, instead of only from `deinit` next to the exe (the host kills the process, so that save was lost). A changed `.slang` file still recompiles | Headless, the bench figure: cold start 2.6 s, warm 1.6 s (SPIR-V hit, pipeline `CACHE HIT`). The pipeline miss was 87 ms here, not the 2.29 s of the earlier full-app log, so the second start dropped by about 1 s, the Slang compile. Touching `gltf_pathtrace.slang` compiled again |
| Embedded DLSS path tracer | CMake embeds `gltf_pathtrace.slang` a second time with `USE_DLSS_SHADER=1` (plus `spvRayQueryKHR`, which its ray-generation shader needs); `PathTracer::isEmbeddedDlssVariant` picks it when the wanted variant is exactly DLSS + guide buffers on a GPU with SER, ahead of the disk cache. Forced reloads still compile from source | Headless, empty cache: the DLSS variant logged "embedded DLSS path tracer, no compile" instead of a ~0.9 s Slang compile; second start, pipeline `CACHE HIT` 7.5 ms. Embedded against the same variant compiled from source (`vk_gltf_reload_shaders`): mean difference 0.13/255, 99th percentile 2. Exe 14.4 → 17.2 MB |
| RTX normal maps without a second cook | A normal map from the texture cache goes to the renderer as the viewer's own cook (`nm=1`), its reference marked `FV_texture_flip_green`; the renderer sets `eTexInfoFlipGreen` and negates the decoded Y (`decodeTangentSpaceNormal`). Before, the export asked for a green-inverted `ng` variant, a second cook at BC7 `basic`. Covers DAZ surfaces (normal and detail normal slots) and GLTFExporter's own conversion for other formats. A normal map with a bump map blended on, and bump maps as normals (`bn`), are still cooked; a GLB for other tools still gets the inverted cook | One 4096² Genesis 9 body normal map at `basic`: 7.4 s on one thread (16 cores here), about 10 CPU-seconds with mips, no longer spent per normal map on the first RTX start. Headless renderer, a lit quad: the map with the extension against the same map inverted by hand, mean difference 0.17/255 (max 2); without the extension 31/255. `test/rtx/exportNormals.test.ts` |
| RTX stream encoder | stb → libjpeg-turbo 3.2 (`frame_stream.cpp` in the fork), 4:2:0 while moving and one 4:4:4 frame once converged; `rtxMaxPixels` defaults to 8.3 MP | RTX 4080: 2.3 MP 25 → 57 fps, 4K 7 → 54 fps |
| Picking & selection bounds | Skinned bounds dropped on every pose change; only visible meshes picked and framed; selection box fitted to sampled vertices | Raised hands and hidden parents pick correctly; box in ~2 ms |
| Picking cost | Deformed meshes posed once per pick with the bake's arithmetic, not per triangle (`viewer/pick.ts`) | Matches three's raycast |
| Texture cook resize and mips | The base resize uses the mips' area filter (parallel, linear light); colour maps averaged by alpha; cook slots weighted by size | 2500² resize 559 → 75 ms, cook 665 → 192 ms |
| Path tracer BVHs and bakes | Posed meshes baked and BVHs built in a worker pool (`workers/bvh.ts`); unchanged meshes keep theirs | — |
| Path tracer tangents | Made in the BVH workers (`workers/tangents.ts`, bit-identical to three's); static meshes get a proxy geometry, so the tracer no longer writes to live geometry | Page-side tangent work 260 ms → 0 per capture |
| Path canonicalization | `dunce::canonicalize` replaces a lossy hand-written strip | — |
| Protocol threads | `spawn_blocking` instead of a thread per request | 600 reads: 62–108 → 11 ms |
| Library scan | `jwalk` parallel walk; thumbnails looked up among the files walked, not stat'ed | 60k `.duf`, cold: 930 → 280 ms |
| Morph and texture listings | `find_files` (a figure's `Morphs` folders, on every figure load) and `index_images` (FBX texture lookup) walk with `jwalk` too; `find_files` lists each folder in name order, so which of two same-named morphs wins no longer depends on the file system | 3,000 morphs, cold: 18–33 → 9–12 ms; 45k images, cold: 800–860 → 380–420 ms; warm unchanged |
| Library grid | Virtual grid (`components/virtualGrid.ts`) replaces the 600-card cap | 20k items: ~30 cards in the DOM; reopen 88 → 24 ms |
| Main-thread decodes | HDR, EXR and TIFF decoded in a worker pool (`workers/decodeJobs.ts`) | Worst stall: 8K EXR 7 s → ~0.1 s; 4K TIFF 1.2 s → ~0.1 s |
| RTX sync payloads | Native `Uint8Array.toBase64`, with a fallback | 2.8 MB: 22 → 1.7 ms |
| RTX export textures | Cooked KTX2 files referenced from the glTF instead of re-encoded | — |
| DSON parse | Decompressed and parsed in workers; bulk tables come back as typed arrays (`workers/dsonJobs.ts`, `loaders/dson/rows.ts`) | — |
| SubD | Catmull-Clark in the mesh worker, checked against OpenSubdiv (`subdiv/catmark.ts`); morphs and skin refine through the same stencils | — |
| Pose → corrective → morph | Formulas compiled once into one graph (`pose/erc.ts`); `MorphSet.flush` applies weight differences only | — |
| Welded normals | No per-triangle allocation; partial re-weld around moved vertices (`workers/normals.ts`) | — |
| Load-path allocations | Index rebuild for geografts and item fitting fill typed arrays | SubD 2 index rebuild 136 → 14 ms |
| Cooked texture serving | `read_levels` validates a cache file's header and index (`read_index`), then reads only the levels it sends, each into its place; a damaged entry is cooked again instead of panicking a texture server thread for good. Paths handed to the RTX renderer get the same check (`cooked_checked`) | 8K entry at 4K: 70–85 → 11–19 ms; at full size unchanged |
| Normal map compression | Normal maps (the `nm=1` request from the material parser, and the RTX export's `ng` / `bn` variants) cook at BC7's `basic` preset instead of `ultra_fast` | Pore normal map, angle error mean / worst: 7.0° / 71° → 2.8° / 31°, at about 10× the cook time |
| Camera damping | `SmoothOrbitControls` (`viewer/controls.ts`) damps each update by the time since the last, frames and pointer events alike, so "Smooth motion" glides the same at any frame rate and mouse rate | 1/6 s into a flick: 0.46 rad at 30 fps, 0.76 at 144 with the fixed factor; 0.57 at every rate now |
| Frame timing | The stats overlay shows GPU time per frame from WebGPU timestamp queries (`trackTimestamp`, read back only while it shows) and the page's time per drawn frame, instead of the vsync-capped interval | Software renderer: passes sum to 187–208 ms, matching its 5 fps |
| Texture decode limit | `image`'s 512 MiB default raised to 3 GiB in the cooker (`MAX_DECODE_BYTES`) | A 16K source cooked (it failed before) |
| Missing-dependency scan | `missing_dependencies` reads and gunzips `.duf` files on rayon | 600 files, 13 MB gzipped: 3.3 s → 0.85 s |
| Manifest parsing | `quick-xml` (already built, through `plist`) replaces the hand-written tag scanner; handles `>` in values, single quotes, comments, CDATA | — |
| MCP SSE parsing | Events split at blank lines, multi-line `data` joined (`sse_data` in `rtx.rs`) | — |
| Loose-folder install | `walkdir` replaces a hand-written recursion | — |
| Figure shown before its textures | A DAZ figure is returned and drawn once its geometry and materials are built; maps start as neutral placeholders, load at 1K and are raised by the streamer; exports, the path tracer's atlas and saved images wait for them (`texturesSettled`) | `pnpm bench --ref` (SwiftShader, warm cache): first frame 18.2 → 4.8 s; 981 → 61 MB served; texture memory 853 → 53 MB; final and close-up images identical |
| Items taken off in RTX | Hidden in the renderer's copy instead of a full re-export (`removed` edit) | — |
| Items put on in RTX | Only the item is exported and merged (`vk_gltf_add_scene`, `eMergeAppend`: textures kept, only the item's read) | Headless renderer on lavapipe: a vertex edit survives the merge, the item renders under its parent |
| Benchmark regression gate | `bench/gate.mjs`: a run reduces to a snapshot (medians and final images); `--check` fails on times worse than a relative margin and floor, on any change in bytes, texture memory or request counts, on page errors, and on pictures that moved | Judging logic covered by `test/benchGate.test.ts` (11 tests); not yet run end to end on real baselines, so margins in `ruleFor` are untuned |
| Morph driver per file | Lazy morph files mark the driver dirty (`MorphSet.runDriver`); it runs once when the last in-flight file lands, or after 100 ms if more keep arriving (a run can start further loads), and before an awaited `ensureLoaded` resolves | `test/morphs/driverCoalesce.test.ts`: 40 files arriving together ran the driver 40 times before, once now |
| Shadow redraws | `requestRender` flags the 4096² shadow map unless the change can't reach it (`src/lib/viewer/shadows.ts`): selection, sun edits (the sun flags its own map), skin sliders, and material edits that leave opacity, cutout mode, sidedness and the alpha map alone no longer redraw it; texture swaps do only for a material's alpha map | `test/viewer/shadows.test.ts`. The saved redraws were not counted in a browser run, and a hair cutout's shadow follows its alpha map as before |
| Path tracer data of the old model | `setModel` releases `pathTrace` (bakes, BVHs, atlas, and the atlas's share of the texture budget) when the view is in raster mode and not building; path tracing re-captures on its own | `test/viewer/releasePathTrace.test.ts`. The memory freed was not measured. A tracer released during a build in raster mode is not handled: it stays until the next switch |
| Parsed library files kept between loads | `.dsf` documents (Genesis base meshes, morphs, rigs) are shared by every `DsonStore` through a 256 MiB least-recently-used cache keyed by the file's URL (`parse.ts`); `.duf` files are not kept; `clearDsonCache` runs when an install or uninstall changes the library | `test/loaders/dsonCache.test.ts` (parse counts with a mocked worker). The time saved on a real character swap was not measured |
| One store per load | `loadEnv` makes the load's `DsonStore` (`LoadRequest.store`); the wearable check, `loadDson` and the post-load add-ons read through it, so a scene's `.duf` is fetched and parsed once per load, not two or three times | `test/loaders/dsonStoreShared.test.ts` (fails without the change). The time saved was not measured |
| Morphs folder listing | `listFiles` (`loaders/dson/listing.ts`) reuses a folder's listing for two minutes, so loads that follow don't walk thousands of morph files again; an install or uninstall clears it; a failed walk is not kept | `test/loaders/listing.test.ts`. The walk's real duration was not measured. Morphs installed by another program show up within the two minutes, not at once |
| Morph panel | Flat rows (`morphList.ts`) windowed with `gridWindow` as one column: a group heading or a slider is 32 px, only the rows in view are mounted; "Show more" and its cap are gone, so a search finds every match (it stopped at 150 before); search, "active only" and scroll position live in `morphUi` and survive a visit to another tab | `test/morphList.test.ts`, and a browser check with 3,000 morphs: 18–25 rows in the DOM at any scroll, uniform 32 px rows (a slider is 28 px), the end reachable, 429 of 429 search matches, state restored on return. The real app's Sidebar was not run |
| Stills converge faster (renderer) | While the path tracer accumulates a still (`GltfRenderer::isRefiningStill`) and a stream client is connected, `FrameStream` no longer sleeps to 60 fps; it copies out only the frames the stream is due (`frame_pacing.hpp`). Without a client the 10 fps cap stays | `FramePacing` tests (6, in `vk_gltf_renderer_tests`); a smoke run on lavapipe still streams (99 rendered, 97 sent, JPEG served). The speed-up itself was **not measured**: the software GPU can't exceed the 60 fps cap, and a one-triangle scene made the renderer exit silently |
| One RTX reload per dial drag | `RtxSync` passes every `structure` edit on (it used to pass the first and ignore the rest until the next attach), so `scheduleReload`'s 400 ms debounce waits for the drag to end | `test/rtx/reloadDebounce.test.ts` drives the real `RtxState` and `RtxSync` with a stream of `structure` edits at 60 a second and fake timers, with the export (2 s) and the renderer load (3 s) assumed. Before: a 1 s drag made 2 reloads, 5 s made 2, 20 s made 5 (one every 5.4 s, starting while the drag was still going); the last finished 10.8 s, 10.8 s and 27.0 s in. After: 1 reload each, started 0.4 s after the drag, finished at 6.3 s, 10.2 s and 24.6 s. The real export and load times were not measured |
| No RTX reload for a height or proportion dial | A `skins` edit (`rig.onRest` after `rebind`) carries each skinned mesh's new inverse bind matrices to the renderer as `set_skin` (bone bind times mesh bind matrix, as `GLTFExporter` writes them); the bones' new transforms already went as a `pose` edit. The renderer (`vk_gltf_set_skin`, `AnimationSystem::setInverseBindMatrices`) rewrites the model's accessor and the cached skin tasks and marks the skin's render nodes dirty so the TLAS refits (without that the figure rendered in fragments). A renderer without the op, or a mismatched joint count, falls back to the re-export | `test/rtx/syncSkins.test.ts` (5 tests). End to end on the renderer (lavapipe, a skinned scene, one fixed camera): the scene loaded with new matrices and the original scene plus `set_skin` render identically (0 pixels off by more than 16, mean 0.0001), and differ from the original in 4,614 pixels; two loads of one scene are identical, so that is no noise. A wrong matrix count is refused. The renderer's unit test (`ComputeAnimation.SetInverseBindMatrices…`) compiles but skips here, without the glTF sample assets. The time saved on a real figure was not measured |
| Dependency check reads each package once | `package_references` keeps what a package's `.duf` files refer to for the session (`refcache.rs`, keyed by library folder, the record's `installed_at` and file count; uninstalled packages are forgotten on the next check). The check against the content folders still runs every time, since those change | `refcache.rs` tests (5, run standalone with `rustc --test`: one read for any number of asks, a reinstall reads again, packages and threads kept apart, forgetting). The wiring in `installer.rs` is compile-checked and its test extended (a `.duf` deleted after the first check does not change the answer; a new base figure does), but the crate's test binary does not link on this machine, so that test did not run. The time saved was not measured |
| Slider input once per frame | The morph and pose panels keep the newest value per channel and apply it once per animation frame (`frameBatch.ts`, `setMany`); the selection box is refitted once per frame, before the draw, instead of in every `poseChanged` | `test/frameBatch.test.ts` (a half-second drag is 30 applications at 125 Hz and at 1000 Hz). Bench (software GPU, 60 inputs 8 ms apart, medians of 2 runs, twice): the time each input blocks the page fell from 12.9 ms (p95 25.2) to 0 for the body-shape morph and from 4.1 (12.8) to 0 for the local one. The pose slider was already 0.2 ms. Time to finish the drag was mixed: about half for two drags, about 25% longer for the third, within the quantization of a 2.5 s software frame, so no end-to-end gain is claimed; on a real GPU the saving is the apply cost (about 13 ms for the body-shape morph) times the events beyond one per frame. The selection-box change is not covered by a test (`Viewer` cannot load in the test runner). `frameGapMs.median` is no longer gated: over a dozen frames of seconds each it is either a few ms or a whole frame |
| A material preset without an RTX reload | `applyPreset` still builds the new materials (so skin, hair and layers behave as before) and returns each `{from, to, sameImages}`; `actions.ts` emits a `swapped` edit; `RtxSync` sends `set_material` under the old material's id and remembers that the new one is that material (later inspector edits follow). It does so only when no preset field changed an image and `bakedSignature` (`rtx/gltf.ts`: each texture slot's operation, factors, makeup, bump strength and transform, textures left out) is the same for both, since a bump strength, a makeup weight or the colour of a cutout surface is baked into a cooked image. Otherwise, or for a material the renderer does not have, or if any one of several fails, it re-exports as before | `test/rtx/syncSwap.test.ts` (8 tests; with the bake check disabled three of them fail) and `test/rtx/reloadDebounce.test.ts` (real `RtxState`: a numbers-only preset makes 0 reloads, one that changes an image makes 1). The renderer's `set_material` was not changed, and the run against a real renderer was not repeated. How common numbers-only presets are in real content was not measured |
| Disk commands off the main thread | `rtx_stop` (shutdown request plus up to 3 s of waiting), `rtx_status` (looks for the executable), `rtx_scratch_dir`, `get_settings`, `set_settings`, `mount_root`, `mount_roots`, `list_dir`, `assets_dir`, `samples_dir` and `gpu_memory` are `async` and run in `spawn_blocking`, as `write_file` already did; `rtx_start` stops a running renderer the same way. The names and what they return are unchanged | `cargo check --tests`; every frontend caller already awaits `invoke`. The freeze itself was not measured: it needs the packaged app and a slow drive or a renderer that is slow to stop |
| Installs leave no orphaned files | An install places its files through `Placement` (`placement.rs`) and writes the package record last; if a file cannot be placed, or the record cannot be written, what the install created is removed again, with the folders that leaves empty. A file that was already there is not deleted (its content was replaced, which cannot be undone) | `placement.rs` tests (5, run standalone with `rustc --test`: undo, a failure midway, an existing file kept, staged moves, a shared folder kept). `installer.rs` uses it and has a new test (a blocked records folder leaves no files); that test is compile-checked but did not run, since the crate's test binary does not link here. A process killed in the middle of an install can still leave files |
| An idle viewer sleeps between wake-ups | The frame loop (`frameLoop.ts`) runs on animation frames while the view changes; once the frame says the view is idle (still for 1.2 s, converged) it steps aside to a 250 ms timer, and `requestRender` (every announced change, the camera controls, captures) wakes it for the next animation frame. A frame that throws keeps the loop going. The 1 s heartbeat draw and the streamer's 250 ms step are unchanged | `bench --idle` (headless Chromium, a 96×72 viewport, 8 s untouched, median of 2): the frame loop ran 34.4 times a second before and 4 after; draws stayed at about 1 a second (the heartbeat); a change to an idle viewer was drawn about 1 ms later. `test/frameLoop.test.ts` (7 tests: the wake-up rate, waking at once, an unannounced change, a throwing frame, stopping). The power saving on a laptop was not measured |
| Edits during an RTX reload | Held and replayed against the new scene (`RtxSync.pause`), instead of dropped | — |
| RTX export texture lookups | Every material's texture slots resolved at once (`beforeParse`), not one round trip at a time | — |
| `write_file` | Runs on a blocking worker, not the main thread | — |
| Settings file | `set_settings` writes through a temporary file and renames it (`settings_file::write_atomic`), so a crash or full disk leaves the old file; `get_settings` keeps an unreadable file as `settings.json.bak` before the defaults replace it | Unit tests run standalone (the crate's test binary doesn't link on Linux) |
| Morph load errors | `morphs.onError` is batched (`batch.ts`): one notice with a count and the first names per burst, each failure in the console | — |
| Library search | Every typed word must match (`libraryText.ts`), in any order, against the name, product, figure, category, path and package | — |
| Library order | Each source (installed, DAZ library, samples) is sorted on its own and the three merged in one pass, so an install sorts only the installed list; the order is the same as one sort of everything | — |
| Overlapping loads | Model loads run one at a time (`LoadQueue`, `loadQueue.ts`): library picks, drops, scene files and wears wait their turn instead of racing, and the busy overlay clears when the last is done. A load that replaces the model (a non-`.duf` file, a scene, Shift-click) cancels everything running or waiting before it through an `AbortSignal` in `LoadRequest`: `loadModel`, `loadDson` and `Wardrobe.wear` stop at their checkpoints, free what they built and never reach the viewer. A scene file stops applying when another model was opened meanwhile | Real loaders in headless Chromium: figure loads aborted at 0–2000 ms all reject with `AbortError`; wears aborted before they attach leave the figure untouched |
| Interrupted cache writes | `write_entry`'s leftover `*.tmp<pid>` files, which nothing counted, evicted or cleared, are swept when the cache opens and on Clear (`TexCache::sweep_tmp`); only ones older than ten minutes, since another instance may be writing | — |
| Node-graph texture disposal | `materialTextures` walks map slots, node graphs and the material's Surface. The detail normal lives in a shader-function closure, and a skin translucency map is never copied to a slot, so neither showed up in the graph. `disposeObject` and `Wardrobe`'s `disposeMaterials` now free those, plus makeup, weight and roughness maps and hair translucency tints; a map used twice is freed once, and freed textures leave the streaming registry | — |
| RTX lighting-preset environment | `RtxState.hdrPath` still passes a chosen `settings.hdri` through untouched. Every other environment is written to `env-${uuid}.hdr` (the built-in studio keeps one texture uuid; each `loadEnvironment` makes a new one) and encoded only when that path isn't the one already sent or the scratch file is gone. A DAZ lighting preset's HDR therefore changes `hdrfile`, and an exposure edit doesn't re-encode. `start` still passes the path as `--hdrfile` when the encode is skipped | — |
| Textures kept across a full RTX reload | A full reload (`SceneVk::create`, and `cleanupScene` on a `scenefile` replace) adopts an unchanged file-backed `VkImage` instead of reading it again. The key is the absolute path, mtime, size, sRGB and whether mipmaps are generated; two images of one file each keep their own image. A changed mtime or path misses. A failed load releases the pool. Embedded images are still decoded. The texture cache marked a hit by rewriting the cooked file's mtime (`touch` in `texcache.rs`), so in the app every reload missed (`reused 0 of 28`); it now stamps and evicts by the access time, and a cooked file's mtime stays put | Headless renderer, two 8×8 files (`bench/rtx-image-reuse.mjs`): the reload logged `reused 2 of 2`; touching one file dropped it to `reused 1 of 2`; an image-less scene dropped tracked image bytes from 4096 to 0. Debug with validation layers: no errors at exit. The app's exports of 2026-10-21: of 4,199 file-backed images in 160 reloads, 3,422 (46 of 52 GB) were the same files as the export before, the most a reload can now keep (a renderer restart empties the pool). The figure's `reloadFullMs` was not measured: this machine's Chrome has no WebGPU adapter, so `pnpm bench --rtx` cannot start the page |
| RTX skin stuck on the thin preview | The renderer submodule had moved from `6e18b3b` to `39664ac`, which branches off below the volume-walk, OptiX-blend and diffuse-exit commits. `nvpro_set_parameters` rejects a whole batch over one unknown name, so the Accumulation refine batch (`optixBlendMax`) never applied: the still view stayed on DLSS-RR at 1 spp with `scatterAsThin`, and the skin came out flat and pink. `ptVolumeDiffuseExit` was refused too. The renderer is back on `6e18b3b` with `vk_gltf_add_scene` picked on top; `dlssPreset` now goes in a call of its own | The app's exact batches sent to the headless renderer: before, the Accumulation refine batch and `ptVolumeDiffuseExit` were rejected (`unknown exposed parameter`); after, all accepted |

---

## Checked and rejected

| Candidate | Why not |
|---|---|
| fast_image_resize | The cooker's own area filter now resizes too: no dependency, and no second filter to drift from the mips. Decoding and BC7 encoding dominate a cook anyway. |
| three-mesh-bvh for picking | `SkinnedMeshBVH` must be refitted after every pose, which reads every posed vertex: about the work of one pick. `acceleratedRaycast` doesn't reach `SkinnedMesh`. |
| virtua / `content-visibility` for the library grid | With rows of equal height the arithmetic is a few lines; `content-visibility` still creates every node. |
| `max-age` / ETag on thumbnails | The browser already reuses loaded images within a session (0 requests on scroll-back or reopen). Root ids (`r0`, `r1`…) follow mount order, so a persisted cache could show another folder's image after a restart. |
| Binary IPC for RTX sync | The renderer's MCP tools take JSON, so Rust would base64-encode anyway; it would save 1.7 ms for a framing format on both sides. |
| Changing the installer's FNV hash | It would change existing package ids. |
| BC4 for grayscale maps | Half the size, but well below the BC7 the cooker uses: 51.7 vs 69.8 dB on a roughness-like map, 41.6 vs 48.4 dB on a bump map. The RTX renderer reads cooked textures as they are, so it would lower the final renders. |
| xxh3_128 for the texture cache key | One 64-bit FNV already makes a collision about 1 in 10¹¹ at the entry counts a 20 GB cache holds; a second crate buys nothing. |
| fflate | Native `DecompressionStream` is already used and is faster. |
| simd-json / sonic-rs | Rust only parses small settings and package JSON. |
| flate2 backend swap | Only on a cold path; DSON gunzip runs in the frontend. |
| zune-jpeg / faster PNG | `image` 0.25 already uses zune-jpeg and png with fdeflate. |
| FBX / OBJ / glTF loaders | Already the three.js addons (with Draco, KTX2 and Meshopt). |
| AnimationMixer | Already used by `Animator`; pose presets read only the last key. |
| mergeVertices / computeVertexNormals / toCreasedNormals | The custom welded normals are seam-free across UV splits. |
| earcut / ShapeUtils | DAZ polygons are quads and triangles; fan triangulation is fine. |
| GPU morph targets for DSON | Hundreds of targets blow the morph texture budget, and the path tracer needs the deformed CPU geometry. |
| meshoptimizer | Figures shouldn't be simplified, and reordering vertices breaks the DSON vertex mapping. |
| three-subdivide | Loop subdivision on triangles, not Catmull-Clark on quads; it also loses the skin and morph mapping. |
| ViewHelper / three-viewport-gizmo | The SVG gizmo is cheaper and also works over the RTX stream. |
| pmndrs `postprocessing` | WebGL-only; the TSL pipeline (GTAO/TRAA) is the right path. |
| ImageBitmapLoader | A step back from the current resize-on-decode with throttling. |
| gltf-transform for "file" export | The export targets Blender, and compression would hurt compatibility. |
| rmcp (MCP client) | Heavy for about 80 lines of working code. |
| win32job / process-wrap | The job object code is about 25 correct lines. |
| notify (file watching) | A refresh flag already exists. |
| basis-universal | BC7 is better on desktop WebGPU. |
| `InstancedMesh` / `BatchedMesh` for repeated props | Copies already share geometry and materials; the web path tracer shares a BVH between them and the RTX export one glTF mesh. What's left is draw calls: about 10 µs of CPU each per pass on 4 cores (100 copies of a three-material prop: 8.6 ms a frame against 1.3 ms instanced; 10 copies: 2.1 against 1.2). Copies placed by hand number a handful, and each is a node that is picked, moved, hidden and synced to the RTX renderer on its own, so every one of those paths would need an instance mapping. Morphed copies can't be instanced at all. The hundreds come from DAZ instances (Open). |
| camera-controls (yomotsu) | Its draw was time-based damping; a small OrbitControls subclass gives that, without rewiring the tween, focus distance, gizmo, bookmarks and point-of-interest code. The idle and refine timers already exist. |
| nvJPEG / NVENC for the RTX stream | libjpeg-turbo already reaches 4K at the render rate. Reopened for latency, not throughput: see "JPEG encoding costs about a frame at 4K". |
| Debounce helpers, tauri-plugin-store, chrono | A few lines each, already correct. |
