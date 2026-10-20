# Library & performance review

Reviewed 2026-10-20 against `master` at `1da4922`, plus the uncommitted `texcache.rs` / `examples/texcook.rs`.

This lists places where a library or built-in feature would beat hand-rolled code, plus hot-path rewrites that turned up along the way. Line numbers are spot-checked but may drift. Benefit figures are estimates; nothing has been benchmarked.

Effort: **S** = hours, **M** = a day or two, **L** = multi-day.

---

## 1. Library replacements, by expected value

### 1.1 RTX stream encoder: stb → libjpeg-turbo — S–M
- **Where:** `native/vk_gltf_renderer/src/frame_stream.cpp:395`. This file lives in our vk_gltf_renderer fork (the `native/vk_gltf_renderer` submodule), so changes are committed there.
- **Now:** every frame is JPEG-encoded on a single thread with `stbi_write_jpg_to_func`. `rtx.svelte.ts` notes that encoding, not ray tracing, limits fps above about 2 MP, and that's why `rtxMaxPixels` defaults to about 2.3 MP.
- **Replace with:** libjpeg-turbo (`tjCompress2`), SIMD-accelerated and typically 5–10× faster than stb. The MJPEG `<img>` and the JS side stay the same.
- **Later options:**
  - nvJPEG: CUDA is already present for OptiX, and it skips the host readback.
  - NVENC H.264 decoded with WebCodecs `VideoDecoder` into a canvas. This is L effort: it needs a new transport, plus a lossless still for refine mode.
- **Why first:** it lifts the resolution cap of the RTX view, the most visible limit.
- **Done (2026-10-20):** libjpeg-turbo 3.2.0 (`tj3Compress8`, SIMD required), 4:2:0 while frames change and one 4:4:4 re-send once converged. Measured while orbiting on an RTX 4080 / Ryzen 9800X3D, stb → turbo: 2.3 MP 25 → 57 fps, 1440p 16 → 56 fps, 4K 7 → 54 fps (now the render rate at every size; encode 3 / 5 / 11 ms). `rtxMaxPixels` defaults to 8.3 MP, with a 4K option. nvJPEG and NVENC aren't needed for 4K60.

### 1.2 Picking & selection bounds — S, done; three-mesh-bvh deferred
- **Where:** `src/lib/viewer/Viewer.ts`: `onPointerUp` (picking), `select` / `updateSelectionBox` (selection box), `frame0`, `fitCamera`, `frameSelection`, `selectionDistance` (framing).
- **Bugs found:**
  - Stale skinned bounds. three caches `SkinnedMesh.boundingBox` / `boundingSphere` on first use and never resets them; `frame0()` fills them at the load pose. The selection box and framing used those load-pose bounds. Worse, `SkinnedMesh.raycast` rejects rays that miss the cached box, so posed parts outside it, such as hands raised above the head, couldn't be picked at all.
  - Hidden parents. The `h.object.visible` check ignored hidden ancestors, so meshes under a group hidden in the scene tree were still picked. `Box3.setFromObject` also counted hidden subtrees when framing.
- **Done (2026-10-20), no library:**
  - The skinned meshes' cached bounds are dropped on every pose, morph and animation change, including seek and stop, and recomputed at the current pose on next use.
  - Picking raycasts only meshes reached by `traverseVisible`; framing uses the visible meshes at their current pose.
  - The selection box (`Box3Helper`) is fitted to at most 8,192 sampled vertices when no exact box is cached (about 2 ms; within 0.4 mm of exact on Genesis 9). An exact fit costs about 0.22 µs per vertex, or 22 ms at 100k vertices, too much per slider step or playback frame.
  - Verified in the dev build: with the figure posed outside its load-pose box, a face click missed with the old bounds and picks the body now; with the model's top-level group hidden, nothing is picked.
- **Why not three-mesh-bvh:**
  - `SkinnedMeshBVH` must be refitted after every pose change, and a refit reads every posed vertex: about the same work as one brute-force pick. It only pays off with many raycasts per pose.
  - `acceleratedRaycast` doesn't reach skinned meshes, because `SkinnedMesh` overrides `raycast`. For static props it only helps once the path tracer has built `geometry.boundsTree`, and that tree goes stale when CPU morphs rewrite positions in raster mode (`PathTrace.ts` only checks `ptPositionVersion` on rebuild).
- **Measured:** a click on Genesis 9 with a coat (36k skinned vertices, no hair) takes 45–55 ms.
- **Revisit when:**
  - hover highlighting or surface tools (painting, pin placement) need many raycasts per pose, or
  - a figure with hair takes more than about 100 ms to pick.
- **Then prefer a GPU ID-buffer pick (M–L) over the BVH.** It renders the pixel under the cursor with mesh IDs, so its cost doesn't grow with triangle count, and it also stops the transparent areas of alpha-cut hair cards from being picked, which no raycast fixes.

### 1.3 Texture cook resize and mips: fast_image_resize — M
- **Where:** `src-tauri/src/texcache.rs:241` (base resize) and `:282-343` (`to_linear` / `downsample` mip chain).
- **Now:**
  - `imageops::resize(Triangle)` resizes the base level on one thread, in gamma space.
  - The mips convert the whole image to an f32 RGBA buffer, then box-filter it. For an 8K source that buffer is about 1 GiB (the code comment says 256 MB), and with `MAX_COOKS = 4` that can reach about 4 GB.
- **Replace with:** `fast_image_resize` 5.x with the `rayon` feature:
  - `create_srgb_mapper()` converts to U16x4 linear, half the memory of f32.
  - SIMD box or supersampling filters.
  - `MulDiv` handles alpha premultiplication.
- **Benefit:**
  - The base resize gets roughly 10× faster.
  - The base level and the mips are both filtered in linear light; today they are inconsistent.
  - Premultiplied alpha stops colour bleeding in hair and transparency maps.

### 1.4 Path tracer BVH builds off the main thread — M
- **Where:** `src/lib/viewer/PathTrace.ts`, `setScene`.
- **Now:** every BVH is built synchronously on the main thread (hence the double-rAF "building" overlay), and they are all rebuilt on every pose change.
- **Replace with:** pre-build the baked geometries with three-mesh-bvh's `ParallelMeshBVHWorker`, using the same options (SAH, `targetLeafSize: 5`). `WebGPUPathTracer` reuses an existing `geometry.boundsTree`. Use `MeshBVH.refit()` when the topology is unchanged.
- **Check:** that the GPU packer accepts trees built in a worker.

### 1.5 Path canonicalization: `dunce` crate — S
- **Where:** `src-tauri/src/protocol.rs:94`.
- **Now:** a hand-written `dunce()` strips `\\?\` by round-tripping through a lossy string.
- **Replace with:** `dunce::canonicalize` / `dunce::simplified`. It is already in `Cargo.lock` through tauri.
- **Benefit:** the crate won't strip the prefix when that would produce an invalid path. That covers trailing dots or spaces (which DAZ archives contain; see `installer.rs:164`), reserved names like `CON`, and paths over 260 characters. It also doesn't mangle paths that aren't valid UTF-8.

### 1.6 Cooked texture serving: partial read / memmap2 + ktx2 — S
- **Where:** `src-tauri/src/texcache.rs:73-77` (`serve`) and `trim_levels`.
- **Now:** `serve` reads the whole cooked file (about 85 MB for an 8K BC7 texture), copies it again to trim levels, and calls `to_vec()` even when nothing is trimmed. Header parsing uses unchecked slicing, so a truncated cache file panics.
- **Replace with:** levels are stored smallest first, so read only the header, the level index and the kept prefix (or `memmap2`). Parse with the `ktx2` crate, or at least use `.get()`.
- **Benefit:** with `max=4096`, about 64 MB of the 85 MB read is skipped, and a bad cache file stops causing a panic.

### 1.7 BC4/BC5 instead of BC7 for everything — M
- **Where:** `src-tauri/src/texcache.rs:356`.
- **Now:** every texture becomes BC7.
- **Replace with:** `intel_tex_2::bc4` (already a dependency) for single-channel sources; detect L8/L16 from `img.color()`. Use `bc5` for normal maps.
- **Benefit:** BC4 is half the size of BC7, and DAZ figures ship many grayscale maps (roughness, bump, transparency, specular).
- **Check:** that three's `KTX2Loader` accepts BC4/BC5 data that isn't Basis-encoded.

### 1.8 Real GPU timing — S
- **Where:** `src/lib/viewer/Viewer.ts:730`.
- **Now:** `frameMs` is the average time between frames, so it reads 16.7 ms whenever vsync caps the frame rate, whatever the actual GPU cost.
- **Replace with:** WebGPURenderer `trackTimestamp: true` plus `resolveTimestampsAsync(TimestampQuery.RENDER/COMPUTE)`, enabled only while the overlay is visible. Or use stats-gl.

### 1.9 Morph sync payloads: native base64 / binary IPC — S
- **Where:** `src/lib/rtx/sync.ts:32-33`.
- **Now:** a hand-rolled `String.fromCharCode` + `btoa` base64 runs on multi-MB vertex buffers at slider rate.
- **Replace with:** native `Uint8Array.prototype.toBase64()` (WebView2 is evergreen Chromium), with a fallback.
- **Better:** send raw bytes with `invoke(cmd, Uint8Array, { headers })` as `write_file` already does, and base64 in Rust. That keeps MB-sized strings out of the JSON IPC.

### 1.10 Library scan: jwalk / ignore — S–M
- **Where:** `src-tauri/src/library.rs:34-94`.
- **Now:** single-threaded `walkdir`. `scan_library` makes up to 3 `is_file()` calls per `.duf` to find thumbnails, and stat calls are expensive on Windows.
- **Replace with:** `jwalk` (use `process_read_dir` in place of `filter_entry`) or `ignore`'s `WalkParallel`. Look thumbnails up in a set of names already seen during the walk.
- **Caveat:** results are already cached per session, so this only speeds up the first scan.

### 1.11 Library grid virtualization and thumbnail caching — S–M
- **Where:** `src/components/Library.svelte:10` (`MAX_SHOWN = 600`) and `src-tauri/src/protocol.rs:125`.
- **Now:** the grid stops at 600 cards and asks the user to narrow the search. The protocol sends `Cache-Control: no-cache` with no ETag, so every reopen re-reads all thumbnails.
- **Replace with:**
  - `virtua` (Svelte 5 `VList` over rows) or `@tanstack/virtual-core`. A zero-dependency fallback is `content-visibility: auto` + `contain-intrinsic-size`.
  - `max-age` or an ETag on thumbnails, and `decoding="async"` on the `<img>` elements.

### 1.12 Manifest.dsx parsing: quick-xml — S
- **Where:** `src-tauri/src/installer.rs:548-621` (`tags`, `attrs`, `unescape_xml`).
- **Now:** about 70 lines of hand-written XML parsing. `tags()` cuts at the first `>` even inside attribute values, and single quotes, comments and CDATA aren't handled.
- **Replace with:** `quick-xml`, which is small and depends only on memchr.
- **Caveat:** the manifests are machine-generated, so these cases are rare in practice.

### 1.13 Protocol handler threads: spawn_blocking — S
- **Where:** `src-tauri/src/protocol.rs`.
- **Now:** `std::thread::spawn` once per request with no limit. A figure load fires hundreds of requests, each reading a whole file.
- **Replace with:** `tauri::async_runtime::spawn_blocking`, tokio's bounded pool of reused threads.
- **Benefit:** less thread churn, and less parallel disk seeking on HDDs. The speed gain is modest.

### 1.14 Archive extraction — S / L
- **Where:** `src-tauri/src/installer.rs:397-447`.
- **Now:** it picks one extractor for good (Windows `tar.exe` preferred over 7-Zip) and never falls back to the other.
- **Cheap fix (S):** retry with 7z when bsdtar fails. Older Windows 10 `tar.exe` builds may not read LZMA `.7z` archives (not verified).
- **Full fix (L):** extract in-process with `zip` + `sevenz-rust2` + `unrar`. That gives per-entry progress, skips promo images without extracting them, and stops depending on installed tools.
- **Caveat:** that's three crates, `unrar` is C++ under its own licence, and nested archives still need staging.

### 1.15 Main-thread decodes: workers — S
- **Where:** `src/lib/viewer/Textures.ts` (`TIFFLoader.parse`) and `src/lib/viewer/Lighting.ts` (`HDRLoader` / `EXRLoader`; an 8K EXR takes about 1 s).
- **Replace with:** a Vite `?worker` wrapper that returns an `ImageBitmap` or `DataTexture` data.
- **Note:** for TIFF this becomes unnecessary once `texcache.rs` serves BC7 KTX2. `KTX2Loader` already handles BC7, and `loaders/gltf.ts` already creates one.

### 1.16 Small Rust items — S each
- `installer.rs` `walk_files`: use `walkdir`, which is already a dependency.
- `lib.rs` `assets_missing`: it gunzips every `.duf` on each call; use rayon `par_iter`.
- `texcache.rs` cache key: two FNV seeds aren't a real 128-bit hash. `xxhash-rust` `xxh3_128` is better (low value).
- `image` decoder limits in `texcache.rs`: the default 512 MiB allocation cap can reject 16K or 16-bit 8K sources, even though they are downscaled straight after. Set explicit `Limits` or call `.no_limits()`.
- Keep the installer's FNV hash: changing it would change existing package ids.

---

## 2. Hot-path rewrites (no library needed, likely the largest wins)

### 2.1 Pose → corrective → morph pipeline — S–M
On every pose slider tick:
1. `PoseRig.updateCorrectives` runs 3 passes over all formulas.
   - It re-parses each input URL with `parseInput` (regex + `decodeURIComponent`).
   - It falls back to a linear `this.morphs.channels.find(...)` (`src/lib/pose/PoseRig.ts:231`).
   - `splineTcb` copies and sorts its knots on every call (`src/lib/pose/formulas.ts:59`).
2. `MorphSet.flush` (`src/lib/morphs/MorphSet.ts:282`) rebuilds the whole mesh:
   - resets the base positions;
   - re-adds every active target, including dozens of static character-shape morphs;
   - recomputes normals, the bounding box and the bounding sphere.

**Fix:**
- Compile formulas once: resolve inputs to typed closures and pre-sort the knots.
- Add a name→channel `Map`; it also covers the other `find`s in MorphSet.
- In `flush`, apply only what changed since the last value (`(w1 − w0) × delta`), or bake the morphs the scene leaves fixed into the base positions.

Estimated several ms to tens of ms saved per tick on a Genesis figure.

### 2.2 `normalsUpdater` allocations — S
`src/lib/loaders/dson/geometry.ts:120`. Each call allocates a new `Float32Array(nv*3)`, plus an array per triangle through `for (const v of [a, b, c])`. That's about 50k allocations per morph update on Genesis 9. Move the buffer out of the closure and unroll the three accumulations.

Keep the custom welded-normal algorithm itself: it's correct, and `computeVertexNormals` would show seams at UV splits.

### 2.3 Load-path allocations — S
- `expandIndices` (`geometry.ts:169`) uses `vals.push(...perVertex[i])`, on top of a per-delta `.map` in `morphs.ts`.
- `buildGeometry` builds number arrays with `slice`/`map`.

A two-pass fill into preallocated typed arrays is faster. The gain is modest.

### 2.4 Tangents — S (M for MikkTSpace)
No tangent attribute is generated anywhere. Raster normal mapping falls back to derivative-based tangents, while three-gpu-pathtracer computes its own, so the two renderers use different tangent bases. That shows up in raster-vs-path-tracer comparisons.

- **Simple:** call `geometry.computeTangents()` after `buildGeometry`.
- **MikkTSpace:** `BufferGeometryUtils.computeMikkTSpaceTangents` de-indexes the geometry, so compute it on a scratch copy and scatter back to keep the `dsonIndex` / `firstSplit` mapping.
- **Caveats:** CPU morphs won't update tangents, and DAZ's own tangent basis isn't known to be MikkTSpace.

---

## 3. Larger projects worth knowing about

| Project | What it involves | Effort |
|---|---|---|
| **DSON parse off the main thread** | Run fetch, gunzip and `JSON.parse` in a worker pool, or in Rust (serde_json and flate2 are already dependencies). Return slimmed docs with transferable typed arrays, because structured-cloning a full doc back costs about as much as parsing it. Morph deltas are stored as arrays of small arrays, which costs a lot of memory. | L |
| **SubD** (`dson/figure.ts:8-9` notes it's missing) | OpenSubdiv through a Rust binding: build a stencil table once and apply it to the morphed cage. DAZ figures are authored for SubD level 2. Skin weights must be interpolated through the stencils. | L |
| **Dual-quaternion skinning, more than 4 influences** | `dson/skin.ts` cuts weights to 4, skins linearly only, and approximates TriAx weights. Genesis 8/9 default to blended DQ/linear. No library exists; this means a custom TSL skinning node with a second index/weight pair. It fixes the twisting collapse at shoulders and forearms. | M–L |
| **RTX export without re-encoding textures** | `rtx/export.ts` re-encodes every texture through GLTFExporter's canvas path on each `reloadScene`, and `mergeAlpha` runs two `getImageData` passes on the main thread. Move `mergeAlpha` to an OffscreenCanvas worker (S). Better: reference source or cooked textures by URI (L). | S / L |
| **Instancing repeated props** | Repeated props share geometry, but each copy is its own multi-group `Mesh`. `InstancedMesh` or `BatchedMesh` would cut draw calls. Morph owners and path-tracer support need checking. | M |
| **camera-controls (yomotsu)** | OrbitControls damping is applied per frame, not per unit of time, so it feels different at 144 fps raster and about 30 fps path tracing. camera-controls gives time-based `smoothTime`, `fitToBox` and a `rest` event that could drive the idle and refine timers. It's only worth it if the damping difference bothers anyone. | M |

---

## 4. Considered and rejected

| Candidate | Why not |
|---|---|
| fflate | Native `DecompressionStream` is already used and is faster. |
| simd-json / sonic-rs | Rust only parses small settings and package JSON. |
| flate2 backend swap | Only on a cold path; DSON gunzip runs in the frontend. |
| zune-jpeg / faster PNG | `image` 0.25 already uses zune-jpeg and png with fdeflate. |
| FBX / OBJ / glTF loaders | Already the three.js addons (with Draco, KTX2 and Meshopt). |
| AnimationMixer | Already used by `Animator`. Pose presets read only the last key, so there's nothing to sample. |
| mergeVertices / computeVertexNormals / toCreasedNormals | The custom welded, seam-free normals tied to `dsonIndex` are exactly right. |
| earcut / ShapeUtils | DAZ polygons are quads and triangles, so fan triangulation is fine. |
| GPU morph targets for DSON | Hundreds of targets blow the morph texture budget, and the path tracer needs the deformed CPU geometry. |
| meshoptimizer | Figures shouldn't be simplified, and reordering vertices breaks `dsonIndex`. |
| three-subdivide | Loop subdivision on triangles, not Catmull-Clark on quads; it also loses the skin and morph mapping. |
| ViewHelper / three-viewport-gizmo | The SVG gizmo is cheaper and also works over the RTX stream. |
| pmndrs `postprocessing` | WebGL-only; the TSL pipeline (GTAO/TRAA) is the right path. |
| ImageBitmapLoader | A step back from the current resize-on-decode plus throttling. |
| gltf-transform for "file" export | The export targets Blender, and compression would hurt compatibility. |
| rmcp (MCP client) | Heavy for about 80 lines of working code. Note that the SSE parser doesn't join multi-line `data:` fields. |
| win32job / process-wrap | The job object code is about 25 correct lines. |
| notify (file watching) | A refresh flag already exists. |
| basis-universal | BC7 is better on desktop WebGPU. |
| Debounce helpers, tauri-plugin-store, chrono | A few lines each, already correct. |

---

## 5. Suggested order

1. **2.1 + 2.2:** pose and morph hot path, plus the normals allocations. Cheap, and the biggest change in how the app feels.
2. **1.2:** done: stale skinned bounds and hidden-parent picking fixed without a library. The BVH is deferred (see 1.2 for when to revisit).
3. **1.1:** libjpeg-turbo in the RTX stream.
4. **1.5, 1.6, 1.13:** quick Rust fixes.
5. **1.3, 1.7:** before `texcache.rs` is connected to the protocol, since nothing calls it yet besides `examples/texcook.rs`.
6. Then by need: 1.4, 1.9, 1.10, 1.11, and so on.
