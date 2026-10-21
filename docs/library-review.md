# Library & performance review

Places where a library, a built-in feature or a rewrite would beat the current code. First reviewed
2026-10-20, updated 2026-10-21. Code is referenced by symbol; the code is the source of truth.

Effort: **S** = hours, **M** = a day or two, **L** = multi-day.

---

## Open: worth investigating

Roughly by expected value. Figures here are estimates until measured.

### Cooked texture serving: read only what's sent — S
- **Where:** `TexCache::serve` and `trim_levels` in `src-tauri/src/texcache.rs`.
- **Now:** `serve` reads the whole cooked file (about 85 MB for an 8K BC7 texture), then copies the levels it keeps. Header parsing slices without bounds checks, so a truncated cache file panics.
- **Option:** levels are stored smallest first, so read only the header, the level index and the kept prefix (or `memmap2`). Parse with the `ktx2` crate, or at least `.get()`.
- **Benefit:** with `max=4096`, about 64 MB of the 85 MB isn't read, and a bad cache file stops causing a panic.

### BC4/BC5 instead of BC7 for everything — M
- **Where:** `encode_bc7` in `src-tauri/src/texcache.rs`.
- **Option:** `intel_tex_2::bc4` (already a dependency) for single-channel sources, detected from `img.color()`; `bc5` for normal maps.
- **Benefit:** BC4 is half the size of BC7, and DAZ figures ship many grayscale maps (roughness, bump, transparency, specular).
- **Check first:** that three's `KTX2Loader` and the RTX renderer accept BC4/BC5 that isn't Basis-encoded.

### Real GPU timing — S
- **Where:** `frameMs` in `Viewer.ts` (`onFrame`).
- **Now:** the average time between frames, so it reads 16.7 ms whenever vsync caps the frame rate, whatever the GPU cost.
- **Option:** WebGPURenderer `trackTimestamp: true` with `resolveTimestampsAsync`, only while the overlay is visible; or stats-gl.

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

### Small Rust items — S each
- **`image` decoder limits** (`texcache.rs`): the default 512 MiB allocation cap can reject 16K or 16-bit 8K sources, though they are downscaled straight after. Set explicit `Limits`.
- **`assets_missing`** (`lib.rs`) gunzips every `.duf` on each call; rayon `par_iter` would spread it.
- **`walk_files`** (`installer.rs`) is a hand-written recursion; `walkdir` is already a dependency.
- **Manifest.dsx parsing** (`tags`, `attrs`, `unescape_xml` in `installer.rs`): `tags()` cuts at the first `>` even inside attribute values, and single quotes, comments and CDATA aren't handled. `quick-xml` is small. The manifests are machine-generated, so these cases are rare.
- **MCP SSE parsing** (`rtx.rs`): multi-line `data:` fields aren't joined. The renderer sends one line per event today.
- **Cache key** (`entry_key` in `texcache.rs`): two FNV seeds aren't a real 128-bit hash; `xxh3_128` would be. Low value.

### Instancing repeated props — M
Repeated props share geometry, but each copy is its own multi-group `Mesh`. `InstancedMesh` or `BatchedMesh` would cut draw calls. Check morph owners and path-tracer support first.

### camera-controls (yomotsu) — M
OrbitControls damping is applied per frame, not per unit of time, so it feels different at 144 fps raster and about 30 fps path tracing. camera-controls has time-based `smoothTime`, `fitToBox` and a `rest` event that could drive the idle and refine timers. Only worth it if the damping difference bothers anyone.

### Follow-ups left by finished work
- **One tangent basis for raster too** — M. The path tracer and RTX already agree; raster builds a per-pixel frame from screen derivatives. Unifying means tangents on the live geometry, made in the mesh worker and kept current by the normal welder under CPU morphs. It also means keeping them out of the RTX export or checking its green-flip convention (`toGltf` writes normal maps "for a mesh without tangents"). The bases differ little on dense SubD figures and most on coarse meshes and mirrored UVs, so compare on real content first. MikkTSpace only if DAZ's basis turns out to be MikkTSpace.
- **`MeshBVH.refit()` for pose-only changes** — S–M. A bake whose topology is unchanged still rebuilds its BVH (`bakeAndBuild` in `workers/bvhJobs.ts`).
- **GPU ID-buffer picking** — M–L, only when needed. A click on Genesis 9 with a coat takes 45–55 ms. Revisit if hover highlighting or surface tools need many picks per pose, or a figure with hair takes over 100 ms. An ID buffer's cost doesn't grow with triangle count, and it would stop alpha-cut hair cards from being picked through.
- **Bounded protocol reads for HDDs** — untested. `protocol::handle` runs on tokio's blocking pool, which allows 512 threads; fewer parallel reads would need a limit of our own.
- **Verbatim paths sent to the frontend** — edge case. `dunce` keeps the `\\?\` prefix where stripping it would break a path, but `samples_dir`, `assets_dir` and `cached_texture_path` replace `\` with `/`, which a verbatim path doesn't allow. Those folders don't hit the cases that keep the prefix.
- **`index_images` and `find_files`** still use single-threaded `walkdir`. Low value: they walk smaller trees, or a whole one once per FBX load.

---

## Done

Measured on 4 cores unless noted; details are in the commit messages.

| Item | What changed | Measured |
|---|---|---|
| RTX stream encoder | stb → libjpeg-turbo 3.2 (`frame_stream.cpp` in the fork), 4:2:0 while moving and one 4:4:4 frame once converged; `rtxMaxPixels` defaults to 8.3 MP | RTX 4080: 2.3 MP 25 → 57 fps, 4K 7 → 54 fps |
| Picking & selection bounds | Skinned bounds dropped on every pose change; only visible meshes picked and framed; selection box fitted to sampled vertices | Raised hands and hidden parents pick correctly; box in ~2 ms |
| Picking cost | Deformed meshes posed once per pick with the bake's arithmetic, not per triangle (`viewer/pick.ts`) | Matches three's raycast |
| Texture cook resize and mips | The base resize uses the mips' area filter (parallel, linear light); colour maps averaged by alpha; cook slots weighted by size | 2500² resize 559 → 75 ms, cook 665 → 192 ms |
| Path tracer BVHs and bakes | Posed meshes baked and BVHs built in a worker pool (`workers/bvh.ts`); unchanged meshes keep theirs | — |
| Path tracer tangents | Made in the BVH workers (`workers/tangents.ts`, bit-identical to three's); static meshes get a proxy geometry, so the tracer no longer writes to live geometry | Page-side tangent work 260 ms → 0 per capture |
| Path canonicalization | `dunce::canonicalize` replaces a lossy hand-written strip | — |
| Protocol threads | `spawn_blocking` instead of a thread per request | 600 reads: 62–108 → 11 ms |
| Library scan | `jwalk` parallel walk; thumbnails looked up among the files walked, not stat'ed | 60k `.duf`, cold: 930 → 280 ms |
| Library grid | Virtual grid (`components/virtualGrid.ts`) replaces the 600-card cap | 20k items: ~30 cards in the DOM; reopen 88 → 24 ms |
| Main-thread decodes | HDR, EXR and TIFF decoded in a worker pool (`workers/decodeJobs.ts`) | Worst stall: 8K EXR 7 s → ~0.1 s; 4K TIFF 1.2 s → ~0.1 s |
| RTX sync payloads | Native `Uint8Array.toBase64`, with a fallback | 2.8 MB: 22 → 1.7 ms |
| RTX export textures | Cooked KTX2 files referenced from the glTF instead of re-encoded | — |
| DSON parse | Decompressed and parsed in workers; bulk tables come back as typed arrays (`workers/dsonJobs.ts`, `loaders/dson/rows.ts`) | — |
| SubD | Catmull-Clark in the mesh worker, checked against OpenSubdiv (`subdiv/catmark.ts`); morphs and skin refine through the same stencils | — |
| Pose → corrective → morph | Formulas compiled once into one graph (`pose/erc.ts`); `MorphSet.flush` applies weight differences only | — |
| Welded normals | No per-triangle allocation; partial re-weld around moved vertices (`workers/normals.ts`) | — |
| Load-path allocations | Index rebuild for geografts and item fitting fill typed arrays | SubD 2 index rebuild 136 → 14 ms |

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
| nvJPEG / NVENC for the RTX stream | libjpeg-turbo already reaches 4K at the render rate. |
| Debounce helpers, tauri-plugin-store, chrono | A few lines each, already correct. |
