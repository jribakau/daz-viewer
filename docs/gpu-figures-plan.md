# Figures on the GPU: plan (2026-10-28)

Item 4 of [foundations-roadmap.md](foundations-roadmap.md). Builds on the retained scene
([retained-scene-plan.md](retained-scene-plan.md)), whose drawers, deform passes and per-drawer
output streams this plan extends. Decisions are marked **E1–E7**. **Signed off 2026-10-28:** E1–E4
as recommended; E5–E7 stand as recommended until asked.

## The plan in one page

A dial step today writes the subdivided mesh on the CPU and uploads it whole. The plan keeps the
morph sum on the CPU but moves it to the cage (the unsubdivided mesh, about 16 times fewer
vertices), and does everything after it on the GPU: subdivision through the stencil tables the
loader already builds, normals, tangents, and DAZ's own skinning (dual quaternion blended with
linear, up to eight influences). A dial then uploads the cage (about 0.3 MB for the body instead of
about 40 MB for the dressed figure) and the GPU makes the rest in about a millisecond.

| Phase | What | Size *(est.)* |
| --- | --- | --- |
| **F0** | Measures and the parity tools: a CPU reference for every new pass, the fake backend running them | S |
| **F1** | GPU subdivision of the morphed cage, in today's order (subdivide, then skin), behind `figureGpuRefine` | M |
| **F2** | Tangents on the GPU, every frame the drawer changes; the 100 ms settle goes | S–M |
| **F3** | DAZ's skinning: up to eight influences, dual quaternion blended with linear by the file's map | M |
| **F4** | DAZ's order: skin the cage, then subdivide the posed cage (E1) | M |
| **F5** | Default on; the CPU drawn-mesh path leaves the live loop; morph targets kept as cage deltas only | M |
| **F6** | Later, each only if measured: GPU-resident cage deltas, live subdivision level, HD morphs (built 2026-11-12: edits per stencil level, renderer docs/developer.md), Genesis 2 TriAx | — |

**What the user sees.** Dial drags as smooth as bone drags (raster about 57 fps instead of about
41); no shading catch-up after a dial is let go; pose drags with correctives stop re-uploading the
body; shoulders and forearms twist without the linear-blend collapse, as in DAZ Studio; elbows bend
as DAZ's do once the cage is skinned before it is subdivided. RTX moving frames gain little: they
spend about 54 ms in the path tracer.

## What the code does today

Measured 2026-10-28 on the harness scene (Mirel dressed, subdivision 2, 4K; runs under
`output/baseline/`), and read from the code:

- **Subdivision** is our own port of OpenSubdiv's Catmark scheme (`figure/subdiv/catmark.*`,
  checked vertex for vertex against OpenSubdiv). It runs once, at load: `mesh::build` refines the
  cage and keeps the stencil tables (`subdiv::Refinement`, one CSR table per level) for the mesh's
  life. Refined points, not limit positions; infinitely sharp boundaries only; UVs face-varying.
- **Sizes at level 2:**

  | Mesh | Cage vertices | Drawn vertices | Triangles | Stencil entries |
  | --- | --- | --- | --- | --- |
  | Genesis 9 body | 25,182 | 410,202 | 804,992 | 3,144,110 |
  | All 11 subdivided meshes of the dressed figure | about 52,900 | about 841,000 | about 1.6 M | about 6.3 M |
  | Strand hair (one-level ribbon refinement) | 426,558 | 853,116 | 814,338 | 853,116 |

- **Morphs** are sparse targets in drawn-vertex space, refined from the DSON cage deltas when their
  file loads (`mesh::target`); each keeps its cage deltas too. A dial step (`MorphSet::setMany` →
  `flush`) adds weight × delta into `BuiltMesh::position` per mesh on the job pool, then re-welds the
  normals (`NormalWelder`, area-weighted over the refined triangles). Then the host copies every
  moved mesh whole into the retained scene (`FigureFeed::moveVertices`) and the residency uploads
  its positions and normals.
- **Dial step cost** (raster dial drag): `setMany` 9–10 ms a step (the body's deltas about 8 ms
  before the parallel split, the weld about 3), `applyMesh` 3–6 ms a frame for about 1.7 M
  vertices, 41.3 fps. Tangents wait for 100 ms of stillness, then cost 15–20 ms for the body.
- **Clothing, dForce and the collider work on the cage.** Followers project the body target's
  cage deltas onto the item's cage and then refine them (`wardrobe::projectTarget`); dForce and the
  collider read `MorphSet::morphedCage` and skin it on the CPU (`figure/dforce/skin.*`, linear, top
  four). None of them reads the drawn positions.
- **Pose steps** move joint matrices only, except where a joint corrective's weight changes: then
  the same CPU flush, weld and whole-mesh upload run as for a dial.
- **Skinning** runs on the GPU over the drawn vertices (`shaders/skinning.comp.slang`): linear
  blend, four influences. The loader reduces DSON weights to four per drawn vertex (eight per level
  while refining). Genesis 9's skin settings ask for something else:
  `general_map_mode: DualQuat`, `blend_mode: BlendLinearDualQuat`, and a blend map that is 0.5 on
  every vertex: DAZ draws Genesis 9 half dual quaternion, half linear. 1,592 of the body's 25,182
  cage vertices (6%) have more than four influences; the cut drops 3.1% of their weight on average,
  25.9% at most; eight influences cover all but 66 vertices.
- **Order:** base → morphs → subdivide → skin. DAZ subdivides the posed cage (the README notes the
  difference at bent elbows).
- **Who reads the drawn CPU positions:** the tangents (`FigureFeed`), the bounds (`fitBounds`, from
  the unskinned base), the glTF build and export, strand-hair votes (once per geometry), emissive
  triangles. Picking is on the GPU and reads none.

## Target design

Per figure drawer, the residency's stage list (the hook retained-scene-plan.md left: "morph →
subdivide → skin → tangents → refit") becomes, in DAZ's order (F4):

1. **Cage in.** The feed sends the morphed cage (`MorphSet::morphedCage`, the sum the collider
   already makes) instead of the drawn mesh: about 25 k vertices for the body.
2. **Skin the cage** (F3's model): per cage vertex up to eight influences; linear and
   dual-quaternion results blended by the file's map. Joint matrices and their dual quaternions
   packed once a frame, as the joint and normal packs are today.
3. **Refine** the posed cage level by level through the stencil tables (one dispatch per level,
   a barrier between): about 3.1 M multiply-adds for the body.
4. **Split** to drawn vertices at UV seams (the map `mesh::build` already has).
5. **Normals** from the refined triangles, area-weighted, through a vertex → triangle adjacency in
   a fixed order (deterministic, as the CPU welder is), so a seam's splits agree.
6. **Tangents** the same way, over the triangles whose materials need them
   (`tinygltf::utils::computeTangents`' arithmetic).
7. **Refit** the drawer's BLAS; previous positions as today.

In F1's order (today's), steps 2 and 3–4 swap: refine the unposed cage, then the existing skin pass
over the drawn vertices; normals are refined-mesh normals skinned by the normal matrices.

**The CPU keeps:** the morph sum, now on the cage only; followers, dForce and the collider (all on
the cage already); a drawn mesh made on demand (`subdiv::refineDense` of the morphed cage) for export
and strand votes. Bounds come from the cage: a refined point is a convex combination of cage points,
so the cage's box holds the subdivided mesh.

**Memory:** the stencil tables about 6.3 M entries (about 50 MB as int32 + float32) for the dressed
figure, plus adjacency for normals and tangents (about 30 MB). Drawn-space morph deltas are no longer
kept once F5 stores targets as cage deltas only, which saves CPU memory and load time
(`refineSparse` per target at load).

## Decisions for the owner

| # | Decision | Recommendation |
| --- | --- | --- |
| **E1** | Order: subdivide then skin (today), or skin the cage then subdivide (DAZ) | Build F1 in today's order, so the look holds while the plumbing changes; switch to DAZ's order in F4 behind a setting, decide by eye at elbows and knees |
| **E2** | Skinning model: linear, four influences (today), or the file's: dual quaternion blended with linear, up to eight | The file's. Genesis 9 asks for it, and it is what removes the twisting collapse at shoulders and forearms |
| **E3** | Where the morph sum runs: the CPU on the cage, or the GPU from resident deltas | The CPU on the cage (est. under 1 ms for the body); resident deltas only if F0's measure says otherwise (F6) |
| **E4** | dForce and the collider skin with the same model as the drawn mesh | Yes: cloth otherwise collides with a linear-blend body drawn as a dual-quaternion one |
| **E5** | Normals: refined-mesh normals (today's look) or limit normals | Refined-mesh normals; limit normals are a look change for another day |
| **E6** | Genesis 2 TriAx (per-axis weights, scale and bulge maps) | Not now: little content uses it; it stays reduced to general weights |
| **E7** | Live subdivision level (today a reload) | After F5, if asked: the tables per level make it a rebuild of the drawer, not of the figure |

## The phases

### F0: measures and parity (S *est.*)

- **Work:** `[fv-time]` scopes for the cage sum, the stencil apply, the weld and the upload per dial
  step; the counts above as a load-time line. A CPU reference for each new pass (stencil apply,
  seam split, normals, tangents, DQ/linear skin) beside the code it mirrors; the fake backend runs
  each pass on shadow bytes, as it runs the skin pass today.
- **Exit:** the reference passes match today's CPU results bit for bit where the arithmetic is the
  same (the stencil apply against `refineDense`, the normals against `NormalWelder`).
- **Measured 2026-10-28:** the cage sum as `MorphSet::morphedCage` makes it (every active target
  re-added, every mesh, serially) takes 3.1 ms a dial step over 489 k cage vertices, 426 k of them
  the strand hair's, which a body dial leaves alone. F1 sums incrementally, as `MorphSet::update`
  does in drawn space today: only the targets whose weight changed, only the meshes they move, on
  the pool (E3's "under 1 ms" stands). `setMany` is 9–10 ms today.

### F1: GPU subdivision of the morphed cage (M *est.*)

- **Work:** `MeshRecord` gains the cage streams and a refinement reference (tables shared per
  geometry); the residency uploads the tables once per geometry and runs refine → split → normals
  into the drawer's base streams before the skin pass. The feed sends the morphed cage on a dial;
  `figureGpuRefine` (default off) chooses the path.
- **Tests:** stencil apply, split and normals against the CPU references (tolerance for the GPU's
  float order where it differs); the residency oracle with cage-fed drawers; the fuzz with them.
- **Measure:** the dial drag (harness `--drags`): raster fps, `setMany`, `applyMesh`, GPU frame.
- **By eye:** a dressed figure dialled in raster and RTX, against the path off.
- **Exit:** raster dial drag at least 55 fps; `applyMesh` under 1 ms; images within the harness's
  parity tolerance of the path off.
- **F1a done 2026-10-28, the plumbing:** `RefineTables` on the record (shared by the feed's records
  of one geometry; the residency uploads them per resident mesh), `shaders/stencil.comp.slang` (the
  levels, and the split as a one-column gather) and `vertex_normals.comp.slang` (area-weighted, the
  welder's triangles in its order). The feed sends `MorphSet::morphedCage` with each vertex edit;
  strand ribbons stay on the CPU. Test `FvPropFeed.ASubdividedFigureIsRefinedFromItsCage` (GPU
  against CPU as fed and after a dial, oracle clean). On the GPU with the dial-drag probe: the
  validation layers clean, the still after the drag matches the path off (mean 0.3 of 255, a few
  hair-tip pixels), `setMany` and `applyMesh` unchanged (8.5 and 5.7 ms against 8.7 and 5.4), as
  expected while the CPU still makes the drawn mesh. The fuzz doesn't make refined meshes yet.
- **F1b done 2026-10-28, the saving:** `MorphSet::cageOnly` (the host points it at the feed's
  `refines`): a flush keeps a refined mesh's morphed cage incrementally (a rebuild every 400, as
  the drawn path) and reports a cage change, fed by `FigureFeed::syncCages` →
  `RetainedScene::setMeshCage`; the drawn positions and normals catch up (`MorphSet::catchUp`)
  once the mesh is still 100 ms, and at `settled()` (wardrobe builds, exports). Prim bounds follow
  the fed positions, so they lag during a drag (selection box and scene bounds only). Test
  `FvPropFeed.ADialMovesARefinedFiguresCageAlone`. Measured (`--drags`, scene camera, off → on,
  runs `20261028-122546-f1b-off` and `-123220-f1b-on`): raster dial drag 41.5 → 47.9 fps,
  `setMany` 9.2 → 5.9 ms a step, `applyMesh` 5.8 → 2.8 ms a frame (57.9 M → 15.0 M vertices
  uploaded), the catch-up 1.6 ms once; RTX dial drag 15.8 → 16.1 fps (hair-bound); held frames
  within the noise floor (0.6–0.7/255). Short of the 55 fps exit, and not for the formulas: a
  per-mesh log showed the strand hair (a follower of the body's dials) re-added and welded on the
  CPU every step, 853 k vertices, 4–5 ms.
- **F1c done 2026-10-28, strand ribbons on the GPU:** `widenRibbons` (now in `mesh_build`) keeps
  each drawn vertex's half width, and `RefineTables::offsets` (per refined vertex, side × half
  width) are added after the last level, so a strand mesh refines as the subdivided ones do. Test
  `FvPropFeed.StrandRibbonsAreRefinedFromTheirPoints` (a hand-made three-strand mesh, as fed and
  moved). Measured (`--drags`, run `20261028-125750-ribbons-on` against `-122546-f1b-off`):
  **raster dial drag 41.5 → 57.0 fps**, level with the bone and prop drags; `setMany` 2.5 ms a
  step, `applyMesh` 1.3 ms; RTX dial drag 16.3 fps (hair-bound); held frames and stills within
  the run-to-run noise, `baseline-gate.py` clean. F1's exit is met with the path on.

### F2: tangents on the GPU (S–M *est.*)

- **Work:** a tangent pass after the normals, over the tangent triangles' adjacency; the feed's
  deferred tangents (`settleTangents`) go for figure meshes.
- **Exit:** tangents within tolerance of `computeTangents` (B71's handedness rule kept); no stale
  shading during a drag.
- **Done 2026-10-28:** `RefineTables::tangentIndices` with their corner adjacency; the residency
  runs `vertex_tangents.comp.slang` after the gather (each drawn vertex over its corners, in
  `computeTangents`' order and arithmetic, the zero-sum and +1 handedness rules kept), and skips
  the tangent upload of such a mesh; the feed sends zeros at first and nothing after, so
  `settleTangents` and the drag's stale tangents are gone for refined meshes (the 15–20 ms at the
  end of a body drag). The fake runs the same floats, so the oracle's skinned-drawer check (I22)
  stays exact against `computeTangents` of the refined base. Test
  `FvPropFeed.ARefinedNormalMappedFiguresTangentsAreMadeOnTheGpu` (as fed, dialled, a cage step).
  On the GPU: validation clean on the dial probe; its still matches F1c's (mean 0.25/255, max 27).

### F3: DAZ's skinning model (M *est.*)

- **Work:** the loader keeps up to eight influences and the skin settings (mode, blend map); the skin
  pass blends linear and dual-quaternion results per vertex; dForce's and the collider's CPU skin
  match (E4). Export keeps four influences and linear (glTF has nothing else), and says so.
- **By eye:** shoulders raised and forearms twisted against DAZ Studio renders of the same pose.
- **Done 2026-10-28, behind `figureDazSkinning`** (a host setting, default off, for figures loaded
  and fed from then on):
  - *Loader:* `skinBinding` reads the skin modifier's `skin_settings`: `DualQuat` is all dual
    quaternion, `BlendLinearDualQuat` blends it with linear by `blend_weights`, read as the dual
    quaternion share (a uniform map kept as one value). Found: Genesis 2 linear, Genesis 3 and 8
    all dual quaternion, Genesis 9 0.5 everywhere, so which end of the map is linear is untested
    by any installed figure. `mesh::skin` keeps the eight strongest beside glTF's four (only where
    a vertex has more than four) and refines a share map as positions.
  - *GPU:* `skinning.comp.slang` takes a second set of four, the joints' dual quaternions
    (`rs::JointDualQuat`: rotation, translation and the stretch left over, Kavan's two-phase
    scheme, packed beside the normal matrices) and the share, and mixes the linear blend with the
    dual quaternion skin; legacy's path passes none. The fake and the oracle share one reference
    skin (`tests/common/skin_reference.hpp`).
  - *CPU (E4):* dForce's and the collider's `CageSkin` take the eight and the share; a vertex's
    dual quaternion skin is affine, so `skinLocal` and `drapeDelta` mix it into the matrix they
    already invert. The solver's pose transition still turns four, linearly.
  - *Export:* glTF's four, linear, with a notice when the figure was drawn otherwise.
  - Tests: twisted joints keep their volume (GPU path and CPU), the second set of four counts,
    the settings parse, the share reaches the records. On the GPU: validation clean; arms raised
    and forearms twisted keep shoulder and upper-arm volume that the linear blend pinches. The
    comparison against DAZ Studio renders is the owner's.

### F4: DAZ's order (M *est.*)

- **Work:** skin the cage (F3's model), then refine, split, normals and tangents from the posed
  cage; a pose step reruns the refine chain for the drawers it moved. Behind a setting until the
  by-eye check (E1).
- **Measure:** the bone drag's GPU frame (the chain now runs per pose frame: est. 1–2 ms for the
  dressed figure).
- **Done 2026-10-28, behind `figureDazOrder`** (a host setting, default off, with
  `figureGpuRefine`; for figures loaded from then on):
  - *Feed:* a refined mesh's record carries its cage's own influences (`dforce::cageSkin`, the
    eight and the shares with DAZ's skinning).
  - *GPU:* the mesh's drawer skins the cage, positions only, then runs the refine chain the
    unposed base runs (stencils, normals, splits, tangents) on the posed cage into its outputs
    (`Residency::refineChains`), so every pose step refines again. The oracle poses and refines
    the cage the same way, so the drawer's streams stay checked exactly.
  - *Fix (from F1b):* a catch-up of the CPU's drawn vertices counted as an edit, so the collider
    ran again and its correction set off the next catch-up, several times a second while a posed
    figure stood; in RTX the still restarted each time (60 s instead of 12.6 s).
    `MeshChange::caughtUp` marks a catch-up, and the host leaves it out of what moved.
  - *Measured* (dressed Genesis 9 at 4K, 2462058 triangles, the same exe with and without
    DAZ's skinning and order): bone drag GPU frame 8.3 → 8.6 ms in real time, 54.0 → 54.4 ms in
    RTX; 57.0 frames/s in real time and 18.0 → 17.7 in RTX. The chain costs well under the
    estimate. Validation clean.
  - The check at elbows and knees against DAZ Studio is the owner's.

### F5: default and cleanup (M *est.*)

- **Work:** the path on by default; `MorphSet` stops writing drawn positions in the live loop;
  targets stored as cage deltas only; export and strand votes refine on demand; docs (README's
  subdivision section, RENDERING_ARCHITECTURE.md, improvements.md).
- **Measure:** load time and RSS against today (no per-target refinement at load).
- **Finished 2026-11-01** ([scene-memory-plan.md](scene-memory-plan.md) step 3): the three settings are
  gone. GPU refine, DAZ's skinning and DAZ's order are the only path, and a posed mesh holds nothing the
  other route would read. Records still go the old way when they can't pose: no cage influences, a morph
  target on the record, or tangents with no tables (no UVs).
- **Done 2026-10-28** (the path on; DAZ's skinning and order stay off until the by-eye check):
  - *Default:* `figureGpuRefine` is on in the host and the app; settings version 7 turns it on
    once for a file saved with its old default.
  - *Live loop:* a refined mesh's CPU drawn vertices are never written while dials move or after:
    no 100 ms catch-up. `MorphSet::catchUp()` brings them up for an export only; a mesh the feed
    does not refine catches up at the next pump. A figure loaded with the path on moves only
    cages from the start (`dson::LoadOptions::cageMorphs`, by `mesh::drawnFromCage`, the rule the
    feed refines by).
  - *Targets:* a `RenderTarget` keeps its cage deltas and refines its drawn deltas the first time
    a flush or a catch-up asks (`RenderTarget::drawn`), so a character's shape, a follower's
    projections and dForce's drape steps refine none. The normal welder is made on first use too.
  - *Bounds:* a refined prim's bounds are its cage's around the cage vertices its vertices are
    made from (a refined point is a convex sum of them), widened by the longest strand offset, so
    the selection box and the auto ground follow a dial without the drawn vertices. They can sit
    a little outside the drawn surface where subdivision pulls it in.
  - *Kept:* strand votes, the UV scale and an emissive area read the drawn positions as loaded
    (the base shape and the fit), as before.
  - *Measured* (same scene, against F4's run with the path on): Figure::load 569 → 431 ms
    (character dials 40.6 → 16.5 ms), renderer RSS 2921 → 2821 MB, a dial drag's first
    projections (`morph.project`) 6.3 → 1.3 ms mean, 20 → 2.2 ms max; drags as before (real-time
    dial 57.4 frames/s, bone 57.1). Validation clean.
  - *Fixed after F5* (renderer 84d97c8): a composition that keeps a refined mesh feeds the cage
    its morphs moved even though its drawn vertices did not change. A restore that wears something
    sets its file's dials before its composition, so a character's expression dial and the
    collider's correction on clothing were lost until then.

## Risks

- **Seams and grafts.** Body and graft are subdivided separately today; a seam that relies on the CPU
  welder's handling must still close when the GPU makes the normals. F1's by-eye check includes a
  geografted figure.
- **Float order.** GPU sums in another order than the CPU's give other last bits: the tests use a
  tolerance where the order differs, and the passes sum in a fixed order (adjacency lists), so a
  frame is reproducible.
- **Frame cost of F4.** Every pose frame runs the refine chain for the drawers it moved; the measure
  decides whether F4 ships on by default.
- **Memory.** About 80 MB more GPU memory for a dressed figure (tables and adjacency); two dressed
  figures double it. The tables are shared between figures of the same geometry.
- **Export and tools** that read `BuiltMesh::position` (the glTF build, `fv_parity`) must take the
  on-demand drawn mesh after F5.

## Where this comes from

Three read-only surveys of the code (2026-10-28: morphs, subdivision, skinning), the harness runs
of 2026-10-28, a load-time count of the refinement sizes, and the Genesis 9 file's skin settings
(`data/DAZ 3D/Genesis 9/Base/Genesis9.dsf`).
