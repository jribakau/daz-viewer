# Native RTX renderer

The **RTX** button in Figure Viewer hands the scene to a native Vulkan path tracer with **DLSS Ray Reconstruction**. It's NVIDIA's open-source [vk_gltf_renderer](https://github.com/nvpro-samples/vk_gltf_renderer) (Apache 2.0) with our changes, built here. We keep those changes in forks, [jribakau/vk_gltf_renderer](https://github.com/jribakau/vk_gltf_renderer) and [jribakau/nvpro_core2](https://github.com/jribakau/nvpro_core2), on a `figure-viewer` branch in each. Both are git submodules of this repo, under `native/`.

## Build

```sh
pnpm rtx:build
```

That runs `native/setup.ps1`. It checks out the `nvpro_core2` and `vk_gltf_renderer` submodules if they're missing (or clone this repo with `--recursive`) and builds `vk_gltf_renderer/_bin/Release/vk_gltf_renderer.exe`. It needs Git, CMake 3.22+, Visual Studio 2022 C++ build tools and the Vulkan SDK 1.4. The first configure downloads Slang, the DLSS SDK, OptiX headers, libjpeg-turbo and NASM (to build libjpeg-turbo's SIMD code) and takes about ten minutes.

The app finds the executable by walking up from its working directory. Set `FIGURE_VIEWER_RTX` to point it somewhere else.

## How the app drives it

The renderer runs as a **headless render server**. It has no window of its own; the app shows its frames and owns all the input.

- **Launch:** `src-tauri/src/rtx.rs` starts `vk_gltf_renderer.exe --headless --frames 0 --mcp --mcpPort <p> --stream --streamPort <q> --size <w> <h> --scenefile … --hdrfile …`. Its output goes to `rtx.log` in the app's cache folder. The process is placed in a kill-on-close job object, so it never outlives the app.
- **Frames:** `--stream` serves every new frame as JPEG over an MJPEG (`multipart/x-mixed-replace`) stream on `http://127.0.0.1:<q>/stream`. The viewport shows that stream in an `<img>` (`src/components/RtxView.svelte`) on top of the real-time canvas. Changing frames are sent with 4:2:0 chroma for speed; once the image stops changing, that frame is sent once more with full 4:4:4 chroma, and unchanged frames after it are not re-sent.
- **Camera:** the viewport's own orbit controls stay active. Every camera change is pushed as `cameraString` over MCP, coalesced so at most one request is in flight.
- **Size:** when the viewport is resized, the app calls `/size?w=&h=` and the renderer re-creates its buffers at the new size before the next frame. Frames are capped by the **Max resolution** setting (default 8.3 MP, 4K). libjpeg-turbo encodes a 4K frame in about 11 ms, so the stream keeps up with the renderer and the GPU sets the frame rate.
- **Settings:** every renderer setting is reachable over MCP (`nvpro_set_parameters`). The app sends exposure, tone mapping, environment intensity, rotation and blur live, and sets fixed exposure (`tmAutoExposure 0`). The **RTX renderer** section of the Render tab sets the bounce limit (`ptMaxDepth`), refining on or off and how (accumulation or DLSS), refine frames (`ptMaxFrames`), samples per pixel for DLSS refining (`ptSamples`), the OptiX denoiser and how much raw accumulation it keeps (`optixBlendMax`), the DLSS input size (`dlssInputSize`) and the frame size cap; all apply live.
- **Render modes:** while the camera or scene changes the renderer runs DLSS Ray Reconstruction at one sample per pixel (`ptSamples 1`). After 500 ms without changes (and no animation playing) the app refines. By default it turns DLSS off and the OptiX denoiser on with `optixAutoDenoiseInterval 1` and adaptive sampling, so the renderer accumulates up to `ptMaxFrames` frames and shows each one denoised, mixing the raw accumulation back in up to `optixBlendMax` by the last frame. With **Refine with: DLSS** it stays on Ray Reconstruction, which keeps its history while the view is still, and raises `ptSamples`. The next change returns to the moving mode. With volume skin, refining also switches the skin from the thin preview to the volume walk (`scatterAsThin 0`).
- **Live scene edits:** `src/lib/rtx/sync.ts` mirrors scene edits into the renderer's copy of the scene with the `vk_gltf_edit` tool (`src/mcp_scene.hpp` lists all tools): material factors and extensions, node visibility and transforms, bone poses, sun colour, intensity and direction, the floor, GPU morph weights, CPU-morphed vertex positions (DAZ shapes and joint correctives; only the vertices that differ from the renderer's copy go, so a slider or a joint sends a region of the mesh rather than all of it), and animation clip, play, pause, seek, speed, loop and stop. Edits are coalesced per target and sent as one batch per frame with at most one call in flight; the renderer applies a batch in one frame. Only a new model, new material objects, texture changes or moved joint centres (a body shape whose formulas move the joints, which changes the skins' inverse bind matrices) re-export the scene; **Reload RTX** does that by hand.
- **Ids:** the export writes each viewer object's uuid into `extras.fvId` of its glTF node, material and mesh primitives. The renderer resolves edits by those ids.
- **Export:** a GLB with the model at its current pose and morphs, the floor and the sun. Hidden objects are exported too and hidden after loading, and the sun and floor are always present, so toggling them stays live. Every texture conversion is the texture cooker's (`src-tauri/src/texcache.rs`): cutout alpha maps merged into base colour, PBRSkin makeup baked over it, normal maps green-inverted, roughness packed as metallic-roughness, bump maps turned into normal maps; a GLB for other tools gets the same cooked images decompressed. Textures that don't come from the cache (a plain folder, the web build) get only GLTFExporter's own conversions. Alpha-hashed hair and lashes go out as BLEND (the renderer's any-hit shader skips a hit with probability 1 − alpha, which is alpha hashing, so soft strand edges survive), bump maps become normal maps (the texture cooker's `bn` variant; glTF has none, and DAZ skin keeps its pores in them), and KTX2 textures are decompressed. PBRSkin makeup is baked into the base colour, and PBRSkin's tiled detail normal map goes out as `FV_materials_detail` (our renderer extension above). Refractive surfaces (corneas, eye moisture) go out opaque so the path tracer refracts them instead of seeing through their raster alpha. Every DAZ surface's material is written from its parsed Surface (`src/lib/rtx/gltf.ts`), never from the real-time material, and live edits send the same material without its textures. DAZ skin is written the way Iray Uber lays it out: `KHR_materials_transmission` at the Translucency Weight with no volume, plus `KHR_materials_scatter` coloured by the Translucency Color map, which the renderer's thin-walled mode turns into back-scatter at the surface, so pale Genesis base colour maps get their translucent warmth without a random walk through open eye sockets. The **Skin** setting in the Render tab switches to a volumetric mode instead: `KHR_materials_volume` + `KHR_materials_scatter` from Iray's own measurements (Transmitted Color over its measurement distance as absorption, SSS Color over its distance as scattering, SSS Direction as anisotropy), a random walk under the skin. Our renderer treats a walk that escapes through an opening in the mesh (eye sockets, mouths) as having left the skin, so open meshes no longer leave dark blotches.
- **Save image:** the `screenshot` parameter writes the full-quality tonemapped frame as PNG, independent of the JPEG stream.

## What our forks change

`vk_gltf_renderer`:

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
- **`FV_materials_detail` (new material extension):** DAZ PBRSkin's detail layer, a detail normal map tiled through its `KHR_texture_transform` and layered on the normal and clearcoat normal under a weight, with a roughness multiplier. It touches the material struct and eval (`shaders/gltf_scene_io.h.slang`, `gltf_material_eval.h.slang`, the `MAT_EXT_DETAIL` / `GLTF_USE_DETAIL` gates), `gltf_material_cache.cpp`, `tinygltf_utils.*`, scene feature detection and macros, compaction and the supported extension list; `docs/developer.md` describes it.
- **`gltf_pathtrace.slang`:** a path inside a volume medium that meets a front face has escaped through an opening in the mesh; the medium ends there instead of darkening everything after it.
- **`gltf_material_eval.h.slang`:** the clearcoat normal map is read in the surface's own tangent frame with its texture info's `scale`, as `KHR_materials_clearcoat` defines it, instead of tilting the base layer's bent normal a second time.

`nvpro_core2`:

- **`nvapp/application.{hpp,cpp}`:** `Application::requestHeadlessResize()`, applied between headless frames with the device idle (every element gets `onResize`). An open-ended headless run (`--frames 0`) advances time with the wall clock, so animations play at real speed; fixed-length runs keep the fixed 1/60 s step.

## Working on the renderer

Each submodule is a normal git repo with `origin` set to our fork and `upstream` to NVIDIA's. Work on its `figure-viewer` branch:

1. Edit, build and commit inside `native/vk_gltf_renderer` (or `native/nvpro_core2`), then `git push`.
2. In this repo, commit the submodule's new commit (`git add native/vk_gltf_renderer`) so the app pins it.

Push the submodule before pushing this repo, or other checkouts will point at a commit they can't fetch. `git submodule update` checks out the pinned commit detached; run `git switch figure-viewer` in the submodule before committing there.

To take NVIDIA's updates: inside the submodule, `git fetch upstream && git merge upstream/main`, resolve any conflicts, rebuild, push, and commit the new submodule commit here.

## Known limitations

- **DLSS needs an NVIDIA RTX GPU.** Without one the renderer still path-traces, without Ray Reconstruction.
- **Stream latency:** a frame is read back one frame-cycle late, then encoded and decoded, so the RTX view trails the mouse by a few frames while orbiting. Stills are exact apart from JPEG compression; **Save image** writes the uncompressed frame.
- **Ghosting on deforming meshes:** skinned and morphed meshes have no per-vertex motion vectors upstream, so Ray Reconstruction can ghost on them while the camera moves.
- **Re-exports encode every texture again:** large DAZ figures take a few seconds when a texture or a material object changes. Other edits are live.
- **Vertex edits are GPU-only:** they don't rewrite the glTF accessors, so saving the scene from the renderer writes the exported shape, and generated tangents go stale under large morphs.
- **Stop restores animated nodes only:** pointer-animated material or light values are not restored.
- **Not bundled:** release installers built with `pnpm tauri build` don't include the renderer yet. Copy `_bin/Release` next to the app as `rtx/` or set `FIGURE_VIEWER_RTX`. A shipped renderer needs libjpeg-turbo's licence notices (BSD-3-Clause, IJG and zlib) alongside it.
