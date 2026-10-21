# Library & performance review

Reviewed 2026-10-20 against `master` at `1da4922`, plus the uncommitted `texcache.rs` / `examples/texcook.rs`.

This lists places where a library or built-in feature would beat hand-rolled code, plus hot-path rewrites that turned up along the way. Line numbers are spot-checked but may drift. Benefit figures for open items are estimates; done items say what was measured.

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

### 1.3 Texture cook resize and mips — done, no library
- **Where:** `resize`, `downsample` and `area_texel` in `src-tauri/src/texcache.rs`.
- **What the review got wrong:**
  - The mips were already parallel (rayon) and averaged in linear light.
  - They never held a whole-image float copy: the first mip reads the 8-bit base through a lookup table. Peak float memory is 80 MiB at 4K and 320 MiB at 8K, not 1 GiB.
  - `MAX_COOKS` was 8, not 4.
- **What was real:**
  - The base resize was a single-threaded `imageops::resize(Triangle)` in gamma space. It only runs when a source is over 8K or its sides aren't multiples of 32, but third-party content is often 1000, 2000 or 3000 px. It was the largest stage of such a cook: 559 of 665 ms at 2500².
  - Neither the resize nor the mips weighted colour by alpha, so transparent texels' colour bled into hair and cutouts.
  - Eight 8K cooks could run at once, about 4.6 GB.
- **Done (2026-10-21), without fast_image_resize:**
  - The base resize uses the mips' area filter: parallel rows, linear light, written straight to bytes.
  - In colour maps, colour is averaged by alpha (the same result as premultiplying) in both the resize and the mips. Data maps stay plain, since their alpha needn't be coverage.
  - Cook slots are weighted by source size: an 8K source takes four.
  - `COOKER_VERSION` was bumped, so existing cache entries are cooked again.
- **Measured** on 4 cores, 2500² JPEG:
  - resize 559 → 75 ms;
  - whole cook 665 → 192 ms.
  - 4K and 8K sources skip the resize and are unchanged.
- **Why no library:** fast_image_resize would add a dependency to do what the existing filter now does, and a second filter that could drift from the mips. Its remaining edge, SIMD, matters little here: decoding and BC7 encoding dominate a cook.

### 1.4 Path tracer BVH builds off the main thread — done
- Posed meshes are baked and their BVHs built in a pool of workers (`src/lib/workers/bvh.ts`), with the tracer's options (SAH, `targetLeafSize: 5`); the tracer reuses each `geometry.boundsTree`.
- Still open: `MeshBVH.refit()` instead of a rebuild when only the pose changed.

### 1.5 Path canonicalization: `dunce` crate — S, done
- **Where:** the mount roots and `cached_texture_path` in `src-tauri/src/protocol.rs`, `samples_dir` and `assets_dir` in `src-tauri/src/lib.rs`.
- **Was:** a hand-written `dunce()` stripped the `\\?\` prefix that `canonicalize` adds on Windows, by round-tripping the path through a lossy string.
- **Done (2026-10-21):** `dunce::canonicalize` replaces it. The crate was already in `Cargo.lock` through tauri, so no new crate is built.
- **What changes:**
  - Ordinary drive paths and `\\?\UNC\` network paths come out as before.
  - The prefix is now kept wherever stripping it would break the path: names with trailing dots or spaces, reserved names such as `CON`, paths over 260 characters, and paths that aren't valid UTF-8 (which the old helper replaced with U+FFFD, producing a path that doesn't exist).
  - These cases are rare in practice: the installer already extracts into numbered staging folders to avoid trailing dots and spaces, and std adds the prefix itself for long paths under a root.
- **Still open:** paths returned to the frontend have `\` replaced by `/`. That breaks one that kept its prefix (a verbatim path takes only backslashes). Only the texture cache, the assets folder and `samples/` are returned this way, and they live in app or repo folders that don't hit those cases.

### 1.6 Cooked texture serving: partial read / memmap2 + ktx2 — S
- **Where:** `src-tauri/src/texcache.rs:73-77` (`serve`) and `trim_levels`.
- **Now:** `serve` reads the whole cooked file (about 85 MB for an 8K BC7 texture), copies it again to trim levels, and calls `to_vec()` even when nothing is trimmed. Header parsing uses unchecked slicing, so a truncated cache file panics.
- **Replace with:** levels are stored smallest first, so read only the header, the level index and the kept prefix (or `memmap2`). Parse with the `ktx2` crate, or at least use `.get()`.
- **Benefit:** with `max=4096`, about 64 MB of the 85 MB read is skipped, and a bad cache file stops causing a panic.

### 1.7 BC4/BC5 instead of BC7 for everything — M
- **Where:** `encode_bc7` in `src-tauri/src/texcache.rs`.
- **Now:** every texture becomes BC7.
- **Replace with:** `intel_tex_2::bc4` (already a dependency) for single-channel sources; detect L8/L16 from `img.color()`. Use `bc5` for normal maps.
- **Benefit:** BC4 is half the size of BC7, and DAZ figures ship many grayscale maps (roughness, bump, transparency, specular).
- **Check:** that three's `KTX2Loader` accepts BC4/BC5 data that isn't Basis-encoded.

### 1.8 Real GPU timing — S
- **Where:** `src/lib/viewer/Viewer.ts:730`.
- **Now:** `frameMs` is the average time between frames, so it reads 16.7 ms whenever vsync caps the frame rate, whatever the actual GPU cost.
- **Replace with:** WebGPURenderer `trackTimestamp: true` plus `resolveTimestampsAsync(TimestampQuery.RENDER/COMPUTE)`, enabled only while the overlay is visible. Or use stats-gl.

### 1.9 Morph sync payloads: native base64 — S, done; binary IPC not worth it
- **Was:** `base64` in `src/lib/rtx/sync.ts` encoded through `String.fromCharCode` and `btoa`. Usually only the changed vertices go (sparse sync), but a whole-body shape on a SubD figure sends them all.
- **Measured** in Chromium 141, for 100k vertices (positions, normals and indices, 2.8 MB):
  - hand-rolled: 22 ms;
  - native `toBase64`: 1.7 ms, with identical output;
  - `invoke`'s JSON serialization of the result: 4 ms.
  - At up to one batch a frame while a slider moves, the old 22 ms alone overran a 16 ms frame.
- **Done (2026-10-21):** `Uint8Array.prototype.toBase64` where the webview has it, the old path where it doesn't (older WebKitGTK, Node 22 in the tests).
- **Binary IPC: not worth it.** The renderer's MCP tools take JSON, so Rust would have to base64-encode for it anyway. Sending raw bytes would save the remaining 1.7 ms of encoding and about a quarter of the bytes handed to Rust, at the cost of a framing format for several buffers plus their ops, on both sides.

### 1.10 Library scan: jwalk — S, done
- **Was:** `scan_library` in `src-tauri/src/library.rs` walked with single-threaded `walkdir`, then made up to three `is_file()` stats per `.duf` to find its thumbnail.
- **Measured** on a generated library: 6,000 product folders, 60,000 `.duf` files, 45,000 thumbnails, and a `data/` tree that is skipped. Linux, 4 cores; every variant found the same items and thumbnails.

  | Variant | Warm cache | Cold cache |
  |---|---|---|
  | Old: walkdir + stats | 344–408 ms | ~930 ms |
  | walkdir + thumbnails from the walk | 223–280 ms | ~700 ms |
  | jwalk + thumbnails from the walk | 193–207 ms | ~280 ms |

  A stat costs more on Windows than here, so the second change should matter more there.
- **Done (2026-10-21):** `jwalk` reads folders in parallel on rayon's pool, using `process_read_dir` for the skips. Thumbnails are looked up among the PNGs the walk saw, ignoring case as Windows and macOS do. `jwalk` brings two small crossbeam crates; the rest was already in through rayon.
- The results stay cached per session, so this speeds up the first scan, and the first after the library folder changes.
- **Not changed:** `index_images` and `find_files` still use `walkdir`. They walk smaller trees, or whole ones once per FBX load.

### 1.11 Library grid virtualization — done, no library; thumbnail caching not needed
- **Was:** the grid stopped at 600 cards and asked the user to narrow the search, so most of a large DAZ library couldn't be browsed. Lifting the cap without virtualization cost too much: 20,000 items made 80k DOM nodes, 3.3 s to open the window and 2.6 s to reopen it.
- **Done (2026-10-21):** a virtual grid, written in-house (`src/components/virtualGrid.ts`).
  - Only the rows in view, plus two either side, are rendered; padding stands in for the rest.
  - The column count is set from the same constants the arithmetic uses, instead of CSS `auto-fill`, so the two can't disagree.
  - Card names are clamped to two lines (the full name is in the tooltip), so every card is one height.
  - A new search or filter starts at the top.
  - With 20,000 items the window holds about 30 cards and 250 nodes. Reopening takes 24 ms instead of 88 ms, and a search keystroke 215 ms instead of 367 ms (both in software rendering).
- **Why no library:** with rows of equal height the arithmetic is a few lines. `virtua` would still need the column count and the row chunking done here. `content-visibility: auto` still creates every node.
- **Thumbnail caching: not needed, and `max-age` would be unsafe.**
  - Within a session the browser reuses a loaded image without refetching, regardless of cache headers (the HTML "list of available images"). Scrolling back and reopening the window made 0 requests.
  - Across sessions, the protocol's root ids (`r0`, `r1`…) follow mount order, so a cached `max-age` thumbnail could show another folder's image after a restart.
  - Thumbnails are small; reading the visible ones again on the first open after a restart costs little.
  - `decoding="async"` is set on the thumbnails.
- **Known limit:** Tab only reaches the cards that are rendered, as in any virtual list.

### 1.12 Manifest.dsx parsing: quick-xml — S
- **Where:** `src-tauri/src/installer.rs:548-621` (`tags`, `attrs`, `unescape_xml`).
- **Now:** about 70 lines of hand-written XML parsing. `tags()` cuts at the first `>` even inside attribute values, and single quotes, comments and CDATA aren't handled.
- **Replace with:** `quick-xml`, which is small and depends only on memchr.
- **Caveat:** the manifests are machine-generated, so these cases are rare in practice.

### 1.13 Protocol handler threads: spawn_blocking — S, done
- **Was:** `protocol::handle` started a thread per request. DSON files, thumbnails and source images go through it; cached textures don't (`texserve.rs` has its own pool of 16).
- **Measured** in a standalone benchmark, 600 DSON-sized reads (96 MB) at once, 4 cores, Linux:
  - a thread per request: 62–108 ms;
  - tokio's blocking pool: 11 ms once warm, with at most 14 threads alive;
  - a fixed pool of 16: 5–7 ms.
  - Thread creation, not the reads, was most of the first figure; Windows usually creates threads more slowly.
- **Done (2026-10-21):** `tauri::async_runtime::spawn_blocking`, as `lib.rs`'s commands already use.
- **What it doesn't do:** bound the parallelism. Tokio allows 512 blocking threads, so fewer parallel HDD seeks would take a limit of our own. Whether one helps on an HDD is untested.
- **Also:** `mounted_file` replaces three copies of the decode-resolve-check code, and the crate is clippy-clean for Windows.

### 1.14 Archive extraction — S / L
- **Where:** `src-tauri/src/installer.rs:397-447`.
- **Now:** it picks one extractor for good (Windows `tar.exe` preferred over 7-Zip) and never falls back to the other.
- **Cheap fix (S):** retry with 7z when bsdtar fails. Older Windows 10 `tar.exe` builds may not read LZMA `.7z` archives (not verified).
- **Full fix (L):** extract in-process with `zip` + `sevenz-rust2` + `unrar`. That gives per-entry progress, skips promo images without extracting them, and stops depending on installed tools.
- **Caveat:** that's three crates, `unrar` is C++ under its own licence, and nested archives still need staging.

### 1.15 Main-thread decodes: workers — S, done
- **Was:** three's loaders decoded on the page's thread. In Chromium on 4 cores, with generated files:
  - an 8K RLE HDR stalled the page for 1.8 s, and an 8K ZIP EXR for 7 s;
  - a 4K LZW TIFF stalled it for 1.2 s.
- **The TIFF note was only half right:** the texture cache does serve BC7 KTX2 now, but TIFF still decodes on the page in four cases:
  - with the cache off (the setting, a GPU without BC, the web build);
  - when a cook fails and the source image is the fallback;
  - in `sourceTexture`, which exports and canvas compositing use;
  - for OBJ and FBX models.
- **Done (2026-10-21):** a pool of decode workers (`src/lib/workers/decodeJobs.ts`) runs the same three loaders.
  - Environments come back as the parsed data, and three's own `DataTextureLoader.createDataTexture` makes the texture from it on the page, so its settings are three's.
  - TIFFs come back as an `ImageBitmap`, scaled in the worker.
  - The worst stall is now about 100 ms for either environment (the fetch) and 65–150 ms for the TIFF.
  - What follows an environment load, uploading it and filtering it for lighting, is GPU work and unchanged.

### 1.16 Small Rust items — S each
- `installer.rs` `walk_files`: use `walkdir`, which is already a dependency.
- `lib.rs` `assets_missing`: it gunzips every `.duf` on each call; use rayon `par_iter`.
- `texcache.rs` cache key: two FNV seeds aren't a real 128-bit hash. `xxhash-rust` `xxh3_128` is better (low value).
- `image` decoder limits in `texcache.rs`: the default 512 MiB allocation cap can reject 16K or 16-bit 8K sources, even though they are downscaled straight after. Set explicit `Limits` or call `.no_limits()`.
- Keep the installer's FNV hash: changing it would change existing package ids.

---

## 2. Hot-path rewrites (no library needed, likely the largest wins)

### 2.1 Pose → corrective → morph pipeline — done
- Formulas are compiled once per file into one graph (`src/lib/pose/erc.ts`): input urls resolve to property keys when the file loads, and one memoised pass evaluates them in dependency order.
- `MorphSet.channel()` looks channels up through a name index.
- `MorphSet.flush` applies only the weight differences and re-welds normals around the vertices that moved.
- Spline knots are copied and sorted only when a file lists them out of order.

### 2.2 Welded normals — done
`src/lib/workers/normals.ts`. Buffers are kept between calls and nothing is allocated per triangle. A morph re-welds only around the vertices it moved, computing each triangle's normal once; sums are in double precision, so a partial update agrees with a full weld; `Math.sqrt` replaces `Math.hypot`, which was about a third of a full weld.

Keep the custom welded-normal algorithm itself: it's correct, and `computeVertexNormals` would show seams at UV splits.

### 2.3 Load-path allocations — S, done
- **What the review named is gone:** `expandIndices` moved into the mesh worker, and `morphs.ts` and `buildGeometry` read DSON tables straight into typed arrays (`rows.ts`).
- **What was left:** three helpers on the page still collected into `number[]` and converted afterwards:
  - `setHiddenPolygons`, which rebuilds the body's index on load for every geograft and whenever the Wardrobe shows or hides one;
  - `projectTarget` / `cageTargetNow`, which fit a worn item to each body morph;
  - `cageDeltas`.
- **Done (2026-10-21):** they fill preallocated typed arrays: sized by a counting pass, or trimmed with `slice`.
- **Measured** in Node:
  - index rebuild: 7.5 → 1.7 ms on the base body, 35 → 3 ms at SubD level 1, 136 → 14 ms at level 2;
  - fitting a 30k-vertex item to one morph: 2.5 → 0.65 ms.
- **Tests:** `test/loaders/dsonGeometry.test.ts` checks each against the old version.

### 2.4 Tangents — path tracer part done; raster left as is
- **What each renderer does:**
  - **Raster:** builds its tangent frame per pixel from screen derivatives (three's `tangentViewFrame`), since meshes have no tangent attribute.
  - **Path tracer:** three-gpu-pathtracer gives any geometry without tangents three's `computeTangents()` in `setScene` (`setCommonAttributes`).
  - **RTX:** the renderer makes its own for a glTF without them (`simpleCreateTangents` in the fork). It uses the same per-vertex UV-gradient method as three, with the same handedness rule.
  - So the path tracer and RTX already agree; only the raster view differs.
- **What the review missed:** the path tracer's tangent fill was the bigger problem.
  - It ran on the page's thread, at 1–4 µs per vertex, for every freshly baked mesh on every capture.
  - On the test figure and shirt at SubD 1 (137k vertices), that was 910 ms on the first capture and about 260 ms after each pose change.
  - For static meshes it wrote the tangents onto the live geometry. The raster view then shaded their normal maps differently after a first capture, and the tangents never followed later CPU morphs.
- **Done (2026-10-21):**
  - The BVH workers make the tangents. `src/lib/workers/tangents.ts` is a typed-array port of `computeTangents`, bit-identical on the same triangles and about 4× faster.
  - A bake makes them from the posed mesh.
  - A static mesh goes to the tracer on a proxy geometry of its own (`staticGeometry` in `src/lib/workers/bvh.ts`), which shares the live attributes but has its own index, BVH and tangents. It is rebuilt when positions, normals or the index change.
  - The page now runs `computeTangents` zero times per capture.
- **Left open: one basis for raster too.**
  - Unifying it would mean tangents on the live geometry, made in the mesh worker, with the normal welder keeping them current under CPU morphs (M).
  - It would also mean either keeping them out of the RTX export or checking its green-flip convention, since `toGltf` writes normal maps "for a mesh without tangents".
  - On dense SubD figures the per-pixel frame and per-vertex tangents differ little; they differ most on coarse meshes and at mirrored UVs. Compare on real content with normal maps before doing it.
  - MikkTSpace isn't worth it until DAZ's own basis is known to be MikkTSpace.

---

## 3. Larger projects worth knowing about

| Project | What it involves | Effort |
|---|---|---|
| **DSON parse off the main thread** — done | Workers decompress and parse (`src/lib/workers/dsonJobs.ts`). The bulk tables come back as transferable typed arrays and the rest as JSON text, since structured-cloning an object graph back costs the page two to three times what parsing it does (`src/lib/loaders/dson/rows.ts`). | — |
| **SubD** — done | Catmull-Clark in TypeScript, checked against OpenSubdiv's own output (`src/lib/subdiv/catmark.ts`), run in the mesh worker; morphs and skin weights refine through the same stencils. | — |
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
4. **1.6:** a quick Rust fix (1.5 and 1.13 are done).
5. **1.7:** the texture cooker (1.3 is done).
6. Then by need: 1.4, 1.9, 1.10, 1.11, and so on.
