# Library & performance review

Places where a library, a built-in feature or a rewrite would beat the current code. First reviewed
2026-10-20, updated 2026-10-21. Code is referenced by symbol; the code is the source of truth.

Effort: **S** = hours, **M** = a day or two, **L** = multi-day.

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

### Follow-ups left by finished work
- **One tangent basis for raster too** — M. The path tracer and RTX already agree; raster builds a per-pixel frame from screen derivatives. Unifying means tangents on the live geometry, made in the mesh worker and kept current by the normal welder under CPU morphs. It also means keeping them out of the RTX export or checking its green-flip convention (`toGltf` writes normal maps "for a mesh without tangents"). The bases differ little on dense SubD figures and most on coarse meshes and mirrored UVs, so compare on real content first. MikkTSpace only if DAZ's basis turns out to be MikkTSpace.
- **`MeshBVH.refit()` for pose-only changes** — S–M. A bake whose topology is unchanged still rebuilds its BVH (`bakeAndBuild` in `workers/bvhJobs.ts`).
- **GPU ID-buffer picking** — M–L, only when needed. A click on Genesis 9 with a coat takes 45–55 ms. Revisit if hover highlighting or surface tools need many picks per pose, or a figure with hair takes over 100 ms. An ID buffer's cost doesn't grow with triangle count, and it would stop alpha-cut hair cards from being picked through.
- **Bounded protocol reads for HDDs** — untested. `protocol::handle` runs on tokio's blocking pool, which allows 512 threads; fewer parallel reads would need a limit of our own.
- **Verbatim paths sent to the frontend** — edge case. `dunce` keeps the `\\?\` prefix where stripping it would break a path, but `samples_dir`, `assets_dir` and `cached_texture_path` replace `\` with `/`, which a verbatim path doesn't allow. Those folders don't hit the cases that keep the prefix.
- **BC5 for normal maps** — M. A little better than BC7 `basic` (2.1° / 28° against 2.8° / 31°), at the same size and a fraction of the cook time. But BC5 stores two channels, so the raster normal-map node, the web path tracer, the RTX renderer's shaders and the GLB export would each have to rebuild z.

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
| nvJPEG / NVENC for the RTX stream | libjpeg-turbo already reaches 4K at the render rate. |
| Debounce helpers, tauri-plugin-store, chrono | A few lines each, already correct. |
