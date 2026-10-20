# Native RTX renderer

The **RTX** button in Figure Viewer hands the scene to a native Vulkan path tracer with **DLSS Ray Reconstruction**. It's NVIDIA's open-source [vk_gltf_renderer](https://github.com/nvpro-samples/vk_gltf_renderer) (Apache 2.0) with a small patch, built here.

## Build

```sh
pnpm rtx:build
```

That runs `native/setup.ps1`. It clones `nvpro_core2` and `vk_gltf_renderer` at the pinned commits, applies `nvpro_core2.patch` and `vk_gltf_renderer.patch`, and builds `vk_gltf_renderer/_bin/Release/vk_gltf_renderer.exe`. It needs Git, CMake 3.22+, Visual Studio 2022 C++ build tools and the Vulkan SDK 1.4. The first configure downloads Slang, the DLSS SDK, OptiX headers, libjpeg-turbo and NASM (to build libjpeg-turbo's SIMD code) and takes about ten minutes.

The app finds the executable by walking up from its working directory. Set `FIGURE_VIEWER_RTX` to point it somewhere else.

## How the app drives it

The renderer runs as a **headless render server**. It has no window of its own; the app shows its frames and owns all the input.

- **Launch:** `src-tauri/src/rtx.rs` starts `vk_gltf_renderer.exe --headless --frames 0 --mcp --mcpPort <p> --stream --streamPort <q> --size <w> <h> --scenefile … --hdrfile …`. Its output goes to `rtx.log` in the app's cache folder. The process is placed in a kill-on-close job object, so it never outlives the app.
- **Frames:** `--stream` serves every new frame as JPEG over an MJPEG (`multipart/x-mixed-replace`) stream on `http://127.0.0.1:<q>/stream`. The viewport shows that stream in an `<img>` (`src/components/RtxView.svelte`) on top of the real-time canvas. Changing frames are sent with 4:2:0 chroma for speed; once the image stops changing, that frame is sent once more with full 4:4:4 chroma, and unchanged frames after it are not re-sent.
- **Camera:** the viewport's own orbit controls stay active. Every camera change is pushed as `cameraString` over MCP, coalesced so at most one request is in flight.
- **Size:** when the viewport is resized, the app calls `/size?w=&h=` and the renderer re-creates its buffers at the new size before the next frame. Frames are capped by the **Max resolution** setting (default 8.3 MP, 4K). libjpeg-turbo encodes a 4K frame in about 11 ms, so the stream keeps up with the renderer and the GPU sets the frame rate.
- **Settings:** every renderer setting is reachable over MCP (`nvpro_set_parameters`). The app sends exposure, tone mapping, environment intensity, rotation and blur live, and sets fixed exposure (`tmAutoExposure 0`). The **RTX renderer** section of the Render tab sets the bounce limit (`ptMaxDepth`), refining on or off, refine frames (`ptMaxFrames`), the OptiX denoiser, the DLSS input size (`dlssInputSize`) and the frame size cap; all apply live.
- **Render modes:** while the camera or scene changes the renderer runs DLSS Ray Reconstruction at one sample per pixel. After 500 ms without changes (and no animation playing) the app turns DLSS off and the OptiX denoiser on with `optixAutoDenoiseInterval 1`, so the renderer accumulates up to `ptMaxFrames` frames and shows each one denoised; the next change turns DLSS back on with it.
- **Live scene edits:** `src/lib/rtx/sync.ts` mirrors scene edits into the renderer's copy of the scene with the `vk_gltf_edit` tool (`src/mcp_scene.hpp` lists all tools): material factors and extensions, node visibility and transforms, bone poses, sun colour, intensity and direction, the floor, GPU morph weights, CPU-morphed vertex positions (DAZ shapes and joint correctives), and animation clip, play, pause, seek, speed, loop and stop. Edits are coalesced per target and sent as one batch per frame with at most one call in flight; the renderer applies a batch in one frame. Only a new model, new material objects or texture changes re-export the scene; **Reload RTX** does that by hand.
- **Ids:** the export writes each viewer object's uuid into `extras.fvId` of its glTF node, material and mesh primitives. The renderer resolves edits by those ids.
- **Export:** a GLB with the model at its current pose and morphs, the floor and the sun. Hidden objects are exported too and hidden after loading, and the sun and floor are always present, so toggling them stays live. Cutout alpha maps are merged into base colour, and KTX2 textures are decompressed. DAZ skin is written as `KHR_materials_diffuse_transmission`. A volumetric `KHR_materials_volume` + `KHR_materials_scatter` mode exists in the exporter but is off by default, because it leaks through open meshes such as eye sockets.
- **Save image:** the `screenshot` parameter writes the full-quality tonemapped frame as PNG, independent of the JPEG stream.

## What the patches change

`vk_gltf_renderer.patch`:

- **`src/frame_stream.{hpp,cpp}` (new):** an nvapp element that copies the tonemapped image into a host-visible buffer every frame (one buffer per frame in flight, read back one cycle later), JPEG-encodes it on a worker thread (libjpeg-turbo, quality 92) and serves `/stream`, `/frame`, `/size` and `/stats` (which includes the average encode time, `encodeMs`) with the cpp-httplib that comes with cpp-mcp. It also paces the headless loop (60 fps with a client, 10 fps without).
- **`main.cpp`:** `--stream`, `--streamPort`, `--streamQuality`, `--streamFps`.
- **`renderer.hpp`:** accessors for the tonemapped image and its size.
- **`CMakeLists.txt`:** the httplib include path, and libjpeg-turbo 3.2.0 built as an external project (static `turbojpeg-static` only). NASM is downloaded on Windows and SIMD is required, so a build can't silently fall back to the much slower plain-C encoder.
- **`benchmarking.cpp`:** no per-frame progress log in an open-ended (`--frames 0`) run.
- **`renderer.cpp`:** `useSolidBackground` is a value instead of a trigger, so it can be set over MCP.
- **`src/mcp_scene.{hpp,cpp}` (new):** the live-edit tools `vk_gltf_scene_info`, `vk_gltf_edit` and single-op versions (`vk_gltf_set_material`, `_set_node`, `_set_light`, `_animation`, `_set_morph_weights`, `_set_vertices`). Objects are addressed by index or by `extras.fvId`. Material edits merge into the tinygltf material (extensions as JSON merge patches) and mark it dirty; node edits go through the scene editor; joint, morph and vertex edits request a skinning/morph pass with BLAS and TLAS refit.
- **`main.cpp`:** `--editable` (implied by `--stream`) and registration of the scene tools.
- **`renderer.{hpp,cpp}`:** the live-edit surface (`editScene`, `queueVertexUpload`, `requestAnimationReconcile`, `sceneGeneration`). An editable session builds every BLAS with `ALLOW_UPDATE` and never compacts. Queued vertex uploads apply at the start of a frame: skinned or morphed primitives get new base geometry, static ones are copied and refit in place. A pending reconcile runs skinning, morphing and the AS refits even when no animation plays. Non-looping playback stops at the clip end; a `seek` flag evaluates a clip at an exact time.
- **`gltf_scene_rtx.{hpp,cpp}`:** per-primitive BLAS refit.
- **`gltf_scene_animation{,_vk}.{hpp,cpp}`:** replace a skinned or morphed primitive's base geometry (GPU buffers and CPU copies).
- **`ui_animation.hpp`:** `loop` and `seek` on `AnimationControl`.

`nvpro_core2.patch`:

- **`nvapp/application.{hpp,cpp}`:** `Application::requestHeadlessResize()`, applied between headless frames with the device idle (every element gets `onResize`). An open-ended headless run (`--frames 0`) advances time with the wall clock, so animations play at real speed; fixed-length runs keep the fixed 1/60 s step.

To update upstream, re-clone at a newer commit, re-apply the patches (`git apply --3way`), rebuild, then refresh the commits in `setup.ps1` and regenerate each patch with `git add -N . && git diff > ../<name>.patch` inside the repo.

## Known limitations

- **DLSS needs an NVIDIA RTX GPU.** Without one the renderer still path-traces, without Ray Reconstruction.
- **Stream latency:** a frame is read back one frame-cycle late, then encoded and decoded, so the RTX view trails the mouse by a few frames while orbiting. Stills are exact apart from JPEG compression; **Save image** writes the uncompressed frame.
- **Ghosting on deforming meshes:** skinned and morphed meshes have no per-vertex motion vectors upstream, so Ray Reconstruction can ghost on them while the camera moves.
- **Re-exports encode every texture again:** large DAZ figures take a few seconds when a texture or a material object changes. Other edits are live.
- **Vertex edits are GPU-only:** they don't rewrite the glTF accessors, so saving the scene from the renderer writes the exported shape, and generated tangents go stale under large morphs.
- **Stop restores animated nodes only:** pointer-animated material or light values are not restored.
- **Not bundled:** release installers built with `pnpm tauri build` don't include the renderer yet. Copy `_bin/Release` next to the app as `rtx/` or set `FIGURE_VIEWER_RTX`. A shipped renderer needs libjpeg-turbo's licence notices (BSD-3-Clause, IJG and zlib) alongside it.
