# The renderer

Figure Viewer's scene lives in a native Vulkan renderer: it loads DAZ figures and glTF models, poses,
morphs and dresses them, draws the real-time view with its rasterizer and RTX with its path tracer and
**DLSS Ray Reconstruction**, and streams the frames into the app. It's NVIDIA's open-source [vk_gltf_renderer](https://github.com/nvpro-samples/vk_gltf_renderer) (Apache 2.0) with our changes, built here. We keep those changes in forks, [jribakau/vk_gltf_renderer](https://github.com/jribakau/vk_gltf_renderer) and [jribakau/nvpro_core2](https://github.com/jribakau/nvpro_core2), on a `figure-viewer` branch in each. Both are git submodules of this repo, under `native/`.

## Build

```sh
pnpm renderer:build
```

That runs `native/setup.ps1`. It checks out the `nvpro_core2` and `vk_gltf_renderer` submodules if they're missing (or clone this repo with `--recursive`) and builds `vk_gltf_renderer/_bin/Release/vk_gltf_renderer.exe`. It needs Git, CMake 3.22+, Visual Studio 2022 C++ build tools and the Vulkan SDK 1.4. The first configure downloads Slang, the DLSS SDK, OptiX headers, libjpeg-turbo and NASM (to build libjpeg-turbo's SIMD code) and takes about ten minutes.

The app finds the executable by walking up from its working directory. Set `FIGURE_VIEWER_RTX` to point it somewhere else.

## How the app drives it

The renderer runs as a **headless scene host**. It has no window of its own; the app shows its frames
and forwards the input. The DAZ figure logic is a Vulkan-free C++ library (`vk_gltf_renderer/figure/`,
target `fv_figure`) hosted by `src/fv_*`; the commands and topics are listed in
`vk_gltf_renderer/src/fv_host.hpp` and `fv_view.hpp`. Only the application thread touches the
renderer's scene: a figure loads on a worker, morph files are read on a pool and taken on the
owner's thread (`Figure::pump()`), and DSON morphs reach the GPU as sparse vertex uploads, never as
dense glTF morph targets.

- **Launch:** `src-tauri/src/native.rs` starts `vk_gltf_renderer.exe --headless --frames 0 --stream --streamPort <p> --fvToken <t> --size <w> <h> --cacheDir …` (the executable is found by `renderer.rs`). Its output goes to `native.log` in the app's cache folder (`rtx/` there, its old name), and `--cacheDir` points it at `rtx/cache`: `pipeline_cache.bin` and `shaders/`, the compiled path-tracer SPIR-V keyed by its macros, compiler options and build. A renderer built before a flag the app passes exits on it; the app says to rebuild. The process is placed in a kill-on-close job object, so it never outlives the app, and is asked to shut down (`session.shutdown`) when the app stops it.
- **Protocol:** loopback HTTP on the stream port, every request with the session's token: `POST /cmd` runs a command, `GET /events` is a server-sent stream of topic snapshots and JSON merge patches the panels read, `POST /input` takes the viewport's pointer, wheel and key events once per animation frame, and `/stream` is the MJPEG frame stream the viewport shows in an `<img>`. Changing frames are sent with 4:2:0 chroma for speed; once the image stops changing, that frame is sent once more with full 4:4:4 chroma.
- **Size:** when the viewport is resized, the app calls `/size?w=&h=` and the renderer re-creates its buffers at the new size before the next frame. Frames are capped by the **Max resolution** setting (default 8.3 MP, 4K).
- **Settings:** lighting, tone mapping, the shadow map and the ground go as one `lighting.set` patch; any other renderer parameter through `params.set`. The Render tab's **RTX** section sets the bounce limit (`ptMaxDepth`), refining on or off and how, refine frames (`ptMaxFrames`), samples per pixel for DLSS refining (`ptSamples`), the OptiX denoiser and how much raw accumulation it keeps (`optixBlendMax`), the DLSS input size (`dlssInputSize`), the DLSS-RR network preset (`dlssPreset`) and the frame size cap; all apply live (`src/lib/native/rtx.ts`).
- **Firefly clamp:** the app sends `ptFireflyClamp` as 16 divided by the tone mapper's exposure: with ACES, AgX and filmic curves everything above that is white anyway, so no visible highlight is cut, while the outliers Ray Reconstruction smears still are.
- **Render modes:** while the camera or scene changes, RTX runs DLSS Ray Reconstruction at one sample per pixel (`ptSamples 1`), with frames encoded for speed. After 500 ms without changes (and no animation playing) the app refines: by default DLSS off and the OptiX denoiser on with `optixAutoDenoiseInterval 1` and adaptive sampling, accumulating up to `ptMaxFrames` frames; with **Refine with: DLSS** it stays on Ray Reconstruction and raises `ptSamples`. Either way the skin leaves the thin preview for the volume walk (`scatterAsThin 0`) and the stream switches to full-chroma frames at JPEG quality 95. The next command or input returns to the moving mode.
- **Materials:** DAZ surfaces are lowered to glTF in the renderer (`figure/materials`): one specular lobe plus a clearcoat from Iray's dual lobes, skin as `KHR_materials_volume` + `KHR_materials_scatter` from Iray's own measurements for RTX (the **Skin** setting picks the volume walk or thin-walled scattering) and without transmission for the real-time view, PBRSkin makeup baked into the base colour, PBRSkin's detail layer as `FV_materials_detail`. Textures come from the app's cooker (`src-tauri/src/texcache.rs`) as BC7 KTX2 files read straight from disk.
- **Save image:** the `screenshot` parameter writes the full-quality tonemapped frame as PNG or JPEG, independent of the JPEG stream.

## What our forks change

`vk_gltf_renderer`:

- **`figure/` (new, target `fv_figure`) and `src/fv_*`:** the Figure Viewer's scene: a Vulkan-free C++ library for DAZ loading, morphs and formulas, posing, wardrobe and fitting, materials, dForce and GLB export, and the host that applies it to the renderer's scene and serves the protocol above (`fv_host`, `fv_view`, `fv_materials`, `fv_lighting`, `fv_protocol`, `fv_events`). Its tests are `tests/figure/`.
- **`src/frame_stream.{hpp,cpp}` (new):** an nvapp element that copies the tonemapped image into a host-visible buffer every frame (one buffer per frame in flight, read back one cycle later), JPEG-encodes it on a worker thread (libjpeg-turbo, quality 92, 4:2:0 chroma while the image changes) and serves `/stream`, `/frame`, `/size` and `/stats` (which includes the average encode time, `encodeMs`) with the cpp-httplib that comes with cpp-mcp. It also paces the headless loop (60 fps with a client, 10 fps without). The quality and chroma can be changed while it runs (`setQuality`, `setFullChroma`); a converged still is re-sent once when they rise.
- **`main.cpp`:** `--stream`, `--streamPort`, `--streamQuality`, `--streamFullChroma`, `--streamFps`; the quality and chroma parameters also apply at runtime over MCP. `--cacheDir` (startup only, not offered over MCP) moves the pipeline cache and the SPIR-V cache out of the executable's folder.
- **`src/pipeline_cache_util.{hpp,cpp}`:** the pipeline cache is saved on a background thread after a pipeline misses it, written to a temporary file and renamed into place (`writeFileAtomic`), and skipped only when its bytes are the ones already on disk.
- **`src/renderer_pathtracer.cpp`:** the from-file path-tracer compile goes through a disk cache in `<cacheDir>/shaders` (`pt-<key>.deps` names the blob and stamps the sources). A forced shader reload bypasses it; the 32 most recently used keys are kept.
- **`CMakeLists.txt`, `renderer_pathtracer.cpp`:** the path tracer is embedded twice, as upstream does it (DLSS off, the variant the still view's OptiX refine uses) and again with `USE_DLSS_SHADER=1` (`gltf_pathtrace.slang_dlss.h`, about 2.8 MB more in the exe). When DLSS engages, `compileShader` takes the second one instead of compiling from source, so the app's variants need no Slang at run time and no `.slang` files next to the exe. Other variants (wireframe, visualization, opacity micromaps, the optimal shader, GPUs without SER) still compile from source, through the disk cache.
- **`src/dlss.{hpp,cpp}`:** `dlssPreset`, the DLSS-RR network preset as a parameter (0 default, 1 D, 2 E); the NGX feature is recreated and its history dropped when it changes, as the UI combo does.
- **`renderer.hpp`:** accessors for the tonemapped image and its size.
- **`CMakeLists.txt`:** the httplib include path, and libjpeg-turbo 3.2.0 built as an external project (static `turbojpeg-static` only). NASM is downloaded on Windows and SIMD is required, so a build can't silently fall back to the much slower plain-C encoder.
- **`benchmarking.cpp`:** no per-frame progress log in an open-ended (`--frames 0`) run.
- **`renderer.cpp`:** `useSolidBackground` is a value instead of a trigger, so it can be set over MCP.
- **`src/mcp_scene.{hpp,cpp}` (new):** the live-edit tools `vk_gltf_scene_info`, `vk_gltf_edit` and single-op versions (`vk_gltf_set_material`, `_set_node`, `_set_light`, `_animation`, `_set_morph_weights`, `_set_vertices`), and `vk_gltf_add_scene`, which merges a file in with each root under the node its `extras.fvParent` names (`SceneMerger::mergeUnder`, `Scene::mergeSceneUnder`, `GltfRenderer::appendSceneFile`: a texture-preserving rebuild that uploads the live copies of edited vertices again). Objects are addressed by index or by `extras.fvId`. Material edits merge into the tinygltf material (extensions as JSON merge patches) and mark it dirty; node edits go through the scene editor; light edits take `color`, `intensity` and `radius` (`extras.radius`, a directional light's angular size); joint, morph and vertex edits request a skinning/morph pass with BLAS and TLAS refit.
- **`main.cpp`:** `--editable` (implied by `--stream`) and registration of the scene tools.
- **`renderer.{hpp,cpp}`:** the live-edit surface (`editScene`, `queueVertexUpload`, `requestAnimationReconcile`, `sceneGeneration`). An editable session builds every BLAS with `ALLOW_UPDATE` and never compacts. Queued vertex uploads apply at the start of a frame: skinned or morphed primitives get new base geometry, static ones are copied and refit in place. A pending reconcile runs skinning, morphing and the AS refits even when no animation plays. Non-looping playback stops at the clip end; a `seek` flag evaluates a clip at an exact time.
- **`gltf_scene_rtx.{hpp,cpp}`:** per-primitive BLAS refit.
- **`gltf_scene_animation{,_vk}.{hpp,cpp}`:** replace a skinned or morphed primitive's base geometry (GPU buffers and CPU copies).
- **`ui_animation.hpp`:** `loop` and `seek` on `AnimationControl`.
- **`FV_materials_detail` (new material extension):** DAZ PBRSkin's detail layer, a detail normal map tiled through its `KHR_texture_transform` and layered on the normal and clearcoat normal under a weight, with a roughness multiplier. It touches the material struct and eval (`shaders/gltf_scene_io.h.slang`, `gltf_material_eval.h.slang`, the `MAT_EXT_DETAIL` / `GLTF_USE_DETAIL` gates), `gltf_material_cache.cpp`, `tinygltf_utils.*`, scene feature detection and macros, compaction and the supported extension list; `docs/developer.md` describes it.
- **`FV_texture_flip_green` (new texture-info extension):** an empty object on a normal texture reference. `gltf_material_cache.cpp` turns it into `eTexInfoFlipGreen` in the texture info's flags (`shaders/gltf_scene_io.h.slang`), and `decodeTangentSpaceNormal` (`gltf_material_eval.h.slang`) negates the normal's Y, which equals inverting the image's green. Listed in the supported extensions (`gltf_scene.cpp`).
- **`gltf_pathtrace.slang`:** a path inside a volume medium that meets a front face has escaped through an opening in the mesh; the medium ends there instead of darkening everything after it. With `ptVolumeDiffuseExit` (`renderer_pathtracer.*`, `shaderio.h`), a scatter walk gathers no light inside (`pathtrace_functions.h.slang`) and leaves the surface it reaches from inside as a Lambertian point in the surface's base colour divided by the medium's multiple-scattering albedo (so lit from the front the skin is its colour map, not the map times the medium's own skin tone), shaded like any surface. The thin preview (`scatterAsThin`) scatters in the base colour alone to match.
- **`gltf_material_eval.h.slang`:** the clearcoat normal map is read in the surface's own tangent frame with its texture info's `scale`, as `KHR_materials_clearcoat` defines it, instead of tilting the base layer's bent normal a second time.
- **`gltf_scene.cpp`:** `createMissingTangentsForModel` also builds tangents for a material with `KHR_materials_anisotropy`, normal map or not. Without them the hit shader falls back to `makeFastTangent`, which ignores the UVs, and the anisotropy rotation, measured from the tangent, points nowhere in particular.
- **`dlss.{hpp,cpp}`, `renderer.cpp`, `resources.hpp`:** `Dlss::evaluate` drops the temporal history when the drawn frame before it did not evaluate (`Resources::drawnFrameCount`): DLSS off from any write path, the other renderer, a compile-skipped frame or OptiX. Frames not drawn once `maxFrames` is reached don't count.

`nvpro_core2`:

- **`nvapp/application.{hpp,cpp}`:** `Application::requestHeadlessResize()`, applied between headless frames with the device idle (every element gets `onResize`). An open-ended headless run (`--frames 0`) advances time with the wall clock, so animations play at real speed; fixed-length runs keep the fixed 1/60 s step.
- **`nvshaders/bsdf_functions.h.slang`:** `volumeExtinctionCoefficient` floors the attenuation distance at 1e-7 instead of 1 mm. The 1 mm floor capped every medium at 1000/m, and since the scattering coefficient came from the unclamped distance, `min(sigma_s, sigma_t)` left skin (0.15 mm mean free path) with no absorption: a white medium.

## Working on the renderer

Each submodule is a normal git repo with `origin` set to our fork and `upstream` to NVIDIA's. Work on its `figure-viewer` branch:

1. Edit, build and commit inside `native/vk_gltf_renderer` (or `native/nvpro_core2`), then `git push`.
2. In this repo, commit the submodule's new commit (`git add native/vk_gltf_renderer`) so the app pins it.

Push the submodule before pushing this repo, or other checkouts will point at a commit they can't fetch. `git submodule update` checks out the pinned commit detached; run `git switch figure-viewer` in the submodule before committing there.

To take NVIDIA's updates: inside the submodule, `git fetch upstream && git merge upstream/main`, resolve any conflicts, rebuild, push, and commit the new submodule commit here.

## Known limitations

- **DLSS needs an NVIDIA RTX GPU.** Without one the renderer still path-traces, without Ray Reconstruction.
- **Stream latency:** a frame is read back one frame-cycle late, then encoded and decoded, so the view trails the mouse by a few frames while orbiting. Stills are exact apart from JPEG compression; **Save image** writes the uncompressed frame.
- **Ghosting on deforming meshes:** skinned and morphed meshes have no per-vertex motion vectors upstream, so Ray Reconstruction can ghost on them while the camera moves.
- **Putting an item on rebuilds the GPU scene:** it builds the glTF again from the scene graph and reloads it (textures already cooked are reused), so a heavy figure pauses briefly. Showing, hiding and taking off only hide the item's nodes; a taken-off item leaves GPU memory at the next rebuild. A geograft still rebuilds, since it changes the body's polygons.
- **Not bundled:** release installers built with `pnpm tauri build` don't include the renderer yet. Copy `_bin/Release` next to the app as `rtx/` or set `FIGURE_VIEWER_RTX`. A shipped renderer needs libjpeg-turbo's licence notices (BSD-3-Clause, IJG and zlib) alongside it.
