# Scenes larger than memory

Asked for on 2026-11-01: build up large scenes without being stopped by memory limits; rework what helps in the long
term. This is the plan, the measurements it stands on, and where it has got to.

## What is true today

Measured with `scripts/memory-limit-check.py` on an RTX 4080 (15.67 GiB heap, budget 15.3 GB idle), driver 617.42, with the
saved settings: subdivision 2. RKS Dejla 9 wearing FE Elegant Wave.

**What a mesh holds, in bytes a triangle** (`render.ledger`), when step 1 measured it and since step 3:

| | Drawn (rays read) | BVH | Remakes a pose | Working | Read by nothing | Total | MB |
|---|---|---|---|---|---|---|---|
| FE Elegant Wave, 9.48M triangles, step 1 | 44 | 63 | 64 | 37 | 80 | 289 | 2615 |
| Now, at rest | 44 | 63 | 64 | 0 | 0 | 171 | 1550 |
| Genesis 9 body, 805K triangles, step 1 | 37 | 63 | 90 | 20 | 67 | 276 | 212 |
| Now, at rest | 37 | 63 | 90 | 0 | 0 | 190 | 145 |

Normals and tangents are 4 bytes each since 2026-11-08 (falcor-ideas.md), after this table: 1TEST's geometry 3,648 → 3,328 MB.

**The whole scene** was 3471 MB at step 1: drawn 437, BVH 636, remake 670, working 358, unread 795, images 536, tables 39. It is
2280 MB at rest now: the same drawn, BVH, remake and images, nothing else. While a pose moves it is 2716 MB: 277 of one chain's
scratch and ribbon axes, 116 of last frame's positions, 43 of BLAS scratch. Those go after 600, 120 and 600 idle frames.

**Settled** (`--parts settle`): under a small squeeze the hair settled and no texture came down. 2489 to 1623 MB with the chain's scratch still there
(it goes when idle), remake 670 to 91, BVH 636 to 317. The still is the same one to five places, and the first pose after it reaches three frames in
375 ms.

**Beyond the scene:** at rest at 1080p the allocator has handed out 2773 MB in blocks of 2908, so the frame's targets and the like
are about 490 MB, and the driver's usage is 4299 MB. About 1.4 GB is outside the allocator, and it is there with the first small
scene too (1.3 GB at a scene of 504 MB): not the scene's, and not yet attributed. The driver's usage varies by up to 260 MB between
runs of the same scene, so the allocator's numbers are the ones to compare (`render.budget`, `native.log`).

**Turning the head** with that hair (`--parts drag`): a GPU frame of 21.5 ms, the path trace 10.9 and DLSS 1.6, so posing, refining
and refitting 9.5M triangles is about 9 ms.

**What a pixel of the frame holds** (the driver's usage from 1080p to 4K, a session per mode): RTX with DLSS 352 B, RTX
without 209 B, the rasterizer 236 B, since both renderers keep their targets sized whichever draws. The old constants were
300 and 48, which held back about 1.1 GB too much in Real-time at 4K.

**System memory** (`--parts ram`, the renderer's working set): the figure 1977 MB; with FE Elegant Wave on 3.47 GB, where step 4 left it at 5.65; taken off
2.09 GB; on and off twice more, 3.47 and 2.09, 3.48 and 2.09, so try-ons don't add up. The sizes that follow are from step 7's 3.51. The hair itself went from 3.65 GB to 1.53. What it holds now, in MB:
the mesh 905 (positions 109, normals 109, UVs 73, indices 108, each triangle's polygon 36, render indices and splits 108, welded triangles 108, stencils 145,
offsets 109), the record's UVs and indices 181, normal tables 144, strand votes 94, and about 200 of smaller things. By arithmetic, with 31.6 GB of RAM here and
13.4 GB of room on the card, about seven such figures fill the RAM and about ten settled ones (1345 MB each) the card, so the two now run out at about the same
scene. That counts the renderer's own share of the 1981 again for each; a second figure's RAM hasn't been measured.
2026-11-03, with a heap trace of every live block of 64 KB and more by the function that made it (the recipe in the renderer's `docs/developer.md`): the
hair was 1424 MiB of them. The record's UVs and triangles copied the mesh's (181) and its drawn positions, normals and UV seam chains were read by
nothing once fed (290); both went (improvements.md, *A worn strand hair holds a third less system memory*), leaving 951 MiB: what the GPU makes it from
and wakes it with (stencils 173, render triangles 109, normal tables 145, offsets 109, the drawn-to-refined map 36), its drawn triangles, polygons and
UVs once (218), and its cage, skin, binding and the body's shapes projected onto it (about 140).
2026-11-03, an address-space walk of the renderer (every region and resident page, by owner; once start-up has settled, as below):
besides the scene, the upload staging ring held 512 MB and Slang's compiler 161 for nothing; both went (improvements.md, *The renderer's
own system memory*), the ring now 128 MB at most at rest. The NVIDIA driver's own heap is about 300 MB. And for about 30 s after every
start the driver recompiles the RTX path tracer on a thread of its own, one core busy, though our pipeline came from the cache in under
20 ms; its compiler's arena swings up to 840 MB and keeps its last peak until a later compile. Not our pipeline cache, the driver's
cache folder, the scene or a deferred operation; nothing of ours to change. A reading of the renderer's memory in that first half
minute counts the arena: compare them 40 s or more after a start.
2026-11-03, a scene restored at once (two dressed figures, a car, a casino strip; textures up to 8192) ran the 31.6 GB out: one sync
decoded and staged every texture, 9.8 GB of staging beside the decoded texels, peak RSS 17.8 GB on the harness and 20 GB in the app,
and the renderer exited when an append failed. A sync now takes 512 MB of textures (`ResidencyOptions::decodeBatchBytes`), and an
append that fails leaves that texture on the default image: the same scene peaked at 7.4 GB with every texture in within 15 s
(improvements.md, *Textures 512 MB a sync*).

**Building a mesh is cheap:** that hair's `mesh::build` takes 783 ms and widening it 131. Its streams are 1163 MB, a third of that with zlib at level 1
(UVs, material ids and most indices next to nothing, positions and normals about 0.9). See "Not doing" on what that decided.

**An item in the scene coming down** (`--parts detail`, FE Elegant Wave):

| | Triangles | MB on the GPU |
|---|---|---|
| All of it, being edited | 9.48M | 1550 |
| All of it, settled, with the chain's scratch still there | 9.48M | 971 |
| Half its strands, being edited | 4.74M | 793 |
| A quarter, being edited | 2.37M | 414 |
| A quarter, settled | 2.37M | 243 |

Made on a worker in 0.46 s for a half and 0.21 s for a quarter; on the way back 0.72 and 1.36 s, measured beside another program. With a quarter on, the renderer's private memory is 2.2 GB less (8091 to 5928 MB)
and its working set 0.9 GB less (3469 to 2612). All of it was back 9 s after room came. With the view moving through all of that, the frame's longest stops of 5898 frames were 174, 129, 113, 113 and 107 ms.

**What first hits want** (`--parts hits`, at 1920 x 1080: RKS Dejla 9 with FE Elegant Wave, and Mia 9 behind and beside her at nine times the distance). The share of each view's hits, by the largest long edge they could show at two texels a pixel:

| View | Share of hits | 256 or less | 512 | 1K | 2K | 4K | 8K |
|---|---|---|---|---|---|---|---|
| Both in frame: the first | 99.1% | 31% | 13% | 52% | 5% | 0 | 0 |
| Both in frame: the second | 0.9% | 100% | 0 | 0 | 0 | 0 | 0 |
| The second, framed as the first was | 100% | 19% | 21% | 58% | 1% | 0 | 0 |
| A close-up of its face | 100% | 1% | 2% | 9% | 33% | 54% | 0 |

So a whole figure at this size has no use for anything over 2K, and hardly any for 2K. Counting costs nothing that shows: a whole rest of 82 to 169 samples with room against counting took 1147 and 1174, 1184 and 1184, 1116 and 1119, 1181 and 1166, 1440 and 1429,
1396 and 1406 ms, in six runs.

Squeezed with the second in view, what gave way first was the first's: its hair to half, or a quarter when squeezed further, and its textures, while the second's that hits want stayed. The two went from 2947 MB as they arrived to about 720 MB. On a close-up of the second's face, what was out of
frame gave way in one step 1.4 s after the view moved, and the face's three textures were on their way to 4K 2.5 s after it. All else came up 13 s later, with the room that was left.

**What stops the frame** (`--parts hitch`, the longest gaps between frames with the view moving; with no one streaming the renderer holds 10 fps until the view
moves, which is probably the 100 ms gaps with nothing happening, not checked). The hair and figure first, then what short of memory does:

| With the view moving | Worst gap |
|---|---|
| Wearing the hair, step 7 / now | 414 ms / 146 to 156 |
| Taking it off | about 80 ms |
| A second figure beside it | about 75 ms |
| Short of memory, 21 textures coming down | 25 ms |
| Room again, those textures going up over 30 s, 1850 frames | 107 ms, then 83, then under 50 |
| Four of the hair at once, on four figures, before / after arrivals | 654, 385, 296 ms / 378, 341, 248, 208 |

A wear on the first figure spends about 15 ms in the feed, where 130 ms went on reading every strand vote each time. Of the four at once, one hair's compose
(84 to 143 ms with four figures in it) and its upload frame (about 150 ms) land in one gap, 1.54 s in all past 100 ms, against 1.65 before arrivals.

**What the card does at and past its budget:**

- Nothing fails. Allocations go on succeeding 5 GB past the budget, and the desktop and the renderer live.
- Up to about the budget an allocation takes under 1 ms. Past it, VMA's next choice is system memory (memory type 0), and
  each 256 MB allocation takes 120 to 330 ms.
- The driver's reported usage goes past the heap's size (20 GB on 16). It counts what went to system memory.
- A block written whole in system memory costs a frame about 60 to 95 ms per GB, the bus's speed.
- With the card full when the hair came, 2.2 GB of the scene (its BLASes and streams) lay in system memory and a frame
  looking at it went from 36 ms to 212 ms: about **6x slower, and it works**.
- An allocation in system memory has no way back by itself, by reading: VMA doesn't move it, so what spills in a
  moment's peak would stay slow.

With what step 5 added, room coming back undoes it by itself: the same hair, 1247 MB of it in system memory at 223 ms a frame, was all back on the card
47 s after the memory was given back, at 35.6 ms (`--parts spill`).

So over-commit isn't a cliff. Pageable device memory isn't needed: spilling already works. What the system has to do is choose
what spills and bring it back, not avoid it at all costs.

## The design

Five concepts, each replacing something ad hoc:

1. **Ledger:** exact bytes per mesh and class, on the GPU and in RAM (`Residency::ledger`, `scene_price.hpp`).
2. **Rungs:** every resident thing has steps down, each with a byte cost and a visual loss: Live, Settled (the picture
   doesn't change), Reduced detail, Parked. Images keep their levels to 256.
3. **Fit:** one pure, Vulkan-free function picks rungs, cheapest loss per byte first, across images and meshes together. It
   generalises `lowerToFit`/`raiseToFit`; `rs::MemoryWatch` stays the *when*.
4. **Cooks:** costly data lives in content-keyed files whose headers state each rung's price. Textures do. Geometry doesn't need to: it builds about as fast
   as it would read.
5. **Hit signal:** what the path tracer actually hits decides what matters.

Giving up goes: idle memory and hidden items; settling what isn't being edited; what rays rarely reach; what they reach;
the face and anything marked Keep full last. Nothing is refused. The floor is Parked: not drawn, listed by name. Everything
rises again when room returns.

## Steps

Each ships alone: a commit and renderer pin, unit tests, and what to look at.

1. **Ledger, true prices, the limit measured.** Done 2026-11-01.
2. **Survive the limit.** Done 2026-11-01. Recoverable failure instead of `NVVK_CHECK` on a mesh's buffers, BLASes, scratch, compaction.
   `Residency::setParked`. `geometryShortfall` and `admitGeometry` in place of a refusal: what can come in smaller does, the rest comes and
   spills, said so. The floor became spilling, not Parked, since spilling works: Parked is for no memory anywhere. Still exiting, with
   both heaps full: the scene's tables, the TLAS, the frame's targets.
3. **Stop holding what nothing reads.** Done 2026-11-01. `gpu-figures-plan.md` F5: DAZ's order, DAZ's skinning and GPU refine the only
   path, their settings gone. Ribbon offsets turn with the pose (they stayed in rest space). No base streams, level outputs, refined
   normals or drawn skin when every user poses; `ensureBase` brings them when one doesn't. One scratch buffer for the chains, going
   when idle with the ribbons' axes and BLAS scratch. `prevPositions` only around writes, its row pointing at the drawn positions at
   rest. 1191 MB off the scene at rest.
4. **RAM stops growing.** Done 2026-11-01. M59, `RefineTables` sharing stencils, `parked` by bytes, a prefetch cap, `GlobalMemoryStatusEx` in the
   watch, `bad_alloc` caught, `commitWear` rolling back, `.fvd` trimmed (L51), the cooker's eviction leaving what is resident alone, a gate on
   large builds, the cooker on half the threads at below-normal priority. Still in system memory, for step 7: a worn hair's 3.4 GB.
5. **One Fit, cheap texture moves.** Done 2026-11-01. `memory_plan.hpp`'s `planToFit`, closed loop: a step at a time (512 MiB), each settling
   before the next. `copyImageLevels` so a lowering costs no disk or decode. Hidden items' rung: let go of until shown. A "same picture"
   sync result, so compaction and swaps stop resetting a still, which starts once more when textures stop moving. What spilled is brought
   back when room returns: an image by a copy, a mesh made again in one sync. Images with no stored levels come down too, by the levels the
   GPU made. The roughness a lobe shares with the base asks for one image, and new cooks of one grey are BC4. A Render panel bar and per-item
   Keep full, saved in the scene. Not done: raising still decodes the whole chain on the frame (the top level is 75% of it, so reading it
   alone saves little), and upload pacing: step 8 measured both and left them, see "Not doing". Spilled tables and TLAS stay where they are.
6. **Settle.** Done 2026-11-01. `Residency::settle`/`wake`, only under memory pressure, between hidden items and textures; the selected figure last,
   and woken as it is selected. Compacted BVHs, one a sync with room for it. `layOutPacks` leaves every drawer's `ran` alone, so a wear no longer skins
   every other figure.
7. **Thin meshes.** Done 2026-11-01, without the cook: see "Not doing". A strand hair whose drawers pose its cage holds no drawn vertices or skin in its record
   (`MeshRecord::thinVertices`), no drawn skin on the CPU until an export asks, no morph base until a catch-up asks, and of its ribbon only the offsets. The
   largest piece was a bug: a wear's dials came before its first sync, so the CPU morphed, welded and kept 930 MB for a mesh the GPU refines
   (`FigureFeed::refinesOnceFed` now). Garments gain from that too. What gives light keeps its vertices, since the emissive table reads them. Left, should it
   be wanted: the record's indices and UVs sharing the mesh's (181 MB), positions and normals made on demand from the cage (218), normal tables made at each
   upload (144). The retry loop for what doesn't fit stays: a try costs a build.
8. **The frame, while things arrive.** Done 2026-11-01, measured first, and less than planned: see "Not doing". A wear's freeze went from 414 ms to about 150. The feed
   adds up each hair's `mat::StrandTally` instead of reading its votes (130 ms to 0.1). `mesh::build` makes the normal tables on the worker. A thin record
   doesn't copy what it is about to let go of. New meshes come a few at a time (`ResidencyOptions::arrivalTriangles`, 16M triangles a sync and always at
   least one, waiting in `Residency::arriving()`), so several hairs no longer build their BVHs in one submission. The 16M wasn't measured against the driver's
   timeout, which nothing here reached, and a single BVH can't be split, so one very large hair still builds in one submission.
9. **Reduced detail for what is in the scene.** Done 2026-11-01. A worn item is built again a step down over the cage it has (`mesh::remade` from `BuiltMesh::source`; `Figure::remakeInputs`,
   `buildRemade`, `commitRemade`), on a worker, and goes in through the feed's ordinary swap, so dials, the pose, a drape and bindings stay: a hair's segments in one piece (`Lines::pieces`, added
   2026-11-08: the same shape in half the triangles, every strand kept, traced slower), then half and a quarter of its strands; a subdivision level less
   for what is subdivided. It goes after settling and after textures reach 2K (`kDetailAfterExtent`), before they go lower: the largest first, the selected figure's last, what is Keep full after every
   texture, and nothing under 32 MB. What shows waits, for as long as settling takes, for what is about to settle. Room back: textures to 2K, then items a step at a time, then the other textures. No tier files:
   `Lines::keep` draws nested shares already, and a build takes under a second. `MeshRef` no longer holds a mesh, which would have kept every old one. Left as they are: a body stays full, not being a worn item;
   a swap restarts a still and DLSS's history, with no motion carried across; an export moves no detail while it runs, and says what it began with.
10. **Hit signal.** Done 2026-11-01, without Cold: see "Not doing". Near full (under a quarter of the budget free, or anything given up already), eight frames of each rest count one pixel in sixteen, per material and by how large a long edge each first hit
    could show (`shaders/hit_signal.h.slang`, `PathTracer::countHits`). A level then weighs its bytes over the hits that would miss it (`ImageFit::weight`), items likewise (`detailSteps`), and an item no ray reaches goes before any texture. A new count is followed through a step
    at each reading of the memory (`Residency::followHits`): with room what hits miss comes back at once, and only that; without, what they want at least twice less makes the room (`lowerForExchange`). Items come back most reached first, those none reach after the textures. Left as they are:
    first hits only, in the path tracer only, so a figure out of view but seen in a mirror counts as out of view; a texture's own tiling isn't in the footprint; moving frames don't count, so what comes down doesn't follow a drag; what hits bring back restarts a still once; a body still isn't a worn item.
11. **Open and export.** Parked 2026-11-01, by the user's decision: nothing here is built. `render.plan` would say beforehand what stays reduced, `render.settle` apply it, counting hits again at the export's size, which can want twice a viewport's. "Render past the limit,
    slower" (about 6x for what the view looks at) at that dialog. DLSS off at export where a parity check allows. Open at rungs, then sharpen, once measured: items and textures already adjust while they load. Until then export works as it did: it holds what it found, says what is reduced, and refuses a size that doesn't fit.

## Not doing, and why

- **Cold** (a mesh in system memory on purpose, step 10 as first written): what rays don't reach gives way with nothing lost in the first hits anyway. All an out-of-view figure with hair still holds by then is about 350 MB, a hair at a quarter (243) and a settled body (about 110), so that is
  all Cold could move. And first hits can't price it: shadow rays and bounces reach a figure out of view, and through system memory each is about 6x slower. If a scene passes every rung, what spills is still whatever came last, not what rays reach least, and that is where to start should it be seen.
- **A geometry cook on disk** (step 7 as planned, `mesh_cook.*`): measured first, as the plan said. Reading and unpacking about 400 MB of zstd takes what the
  783 ms build takes, so a wear gets no faster, and what a cook would let go of for the RAM can mostly go without one. It would have cost 30 GB of disk, a key that
  has to cover every input, and readers that ask first.
- **Cancel tokens** (step 8 as planned): a clear in the middle of a wear lets its work run on for 1.5 s, of a figure 0.44 s, off the frame, and drops the result. The tokens would
  have to reach every parser and builder for that.
- **Raising textures off the frame** (step 8 as planned): 1850 frames, one of 107 ms and one of 83. Prefetch already decodes off the frame.
- **Upload pacing and rows that flip when ready** (steps 5 and 8 as planned): a whole 9.5M-triangle hair costs about 150 ms, once. Rows that flip would touch every
  reader of a mesh's handles for that one gap, and a BVH can't be split anyway.
- **Pageable device memory:** spilling already happens without it, and it would lose the out-of-memory signal.
- **Sparse or tiled textures:** bind cost disputed, no sampler feedback in Vulkan, whole levels win the same 75%.
- **Cluster acceleration structures / RTX Mega Geometry:** about 0.33 GB on Elegant Wave, NVIDIA-only and unratified, no documented LOD
  with deformation. Settling gets most of it; revisit if BVH becomes the largest piece.
- **Ribbons as a closed-form recipe:** with settling and cooks the 56 B/triangle applies only to live hair, for a new compute path and a skin rebuild.
- **Linear swept spheres:** not on this GPU. **Displacement micromaps:** deprecated.
- **Dropping mip tails:** 25% in RTX, but raster and cheap lowering need them.
- **Recooking the cache to BC4:** 22 GB of fan noise. New cooks only.
- **Neural texture compression, prop decimation:** parked until the above shows what is left.

## Re-measuring

`python -I scripts/memory-limit-check.py` (parts `ledger`, `settle`, `ram`, `hitch`, `detail`, `hits`, `drag`, `frame`, `spill`, `limit`). It reads the texture cache through hard links, so it
evicts nothing. The `limit` part goes past the budget, so run it with nothing else on the GPU. A real scene's bytes are in `native.log`'s `[memory]` lines.
