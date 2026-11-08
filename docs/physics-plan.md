# Physics for figures: one solver of our own

Asked for on 2026-11-03 and 11-04. In the user's words: "let's make a coherent plan out of it. No dForce. One unified physics
system of our own." The user chose:
- our own XPBD solver, with no third-party engine (no Jolt, no PhysX);
- it covers the ragdoll (rigid bodies with joints), soft flesh and jiggle, contact deformation, and cloth;
- it runs on the CPU first, then the GPU;
- today's dForce cloth moves onto it, and dForce is retired.

This plan replaces the Jolt-based draft that was here (commit 97faec7). From that draft it keeps:
- the two modes;
- the batched write-back;
- sleep as part of the first ragdoll step;
- the reasoning that resting matters more than speed;
- the VaM step.

It also takes in the user's contact design, [*Body contact deformation: technical
design*](https://claude.ai/artifact/EvRvJjZ67W4Lko15UgsqVX) (a Claude Doc, 2026-11-04). Step 1 builds it, with the changes it
lists.

Steps 1-17 are built (each says when, and what is awaiting a look). Every number marked *est.* is an estimate until a step measures it. Paths are under
`native/vk_gltf_renderer/` unless they start with `src/lib`, `src/components`, `docs/` or `scripts/`.

## Context

What was asked, in order:
1. DAZ animations on a figure. Done 2026-11-03: `figure/pose/pose_clip.hpp`, `FvHost::Impl::applyFigureAnimation`
   (`src/fv_host_scene.cpp:351`), the Anim tab.
2. Physics posing the way Virt-A-Mate (VaM) does it, so VaM clips can play one day. VaM keys about 13 control points per character
   (hip, pelvis, chest, head, hands, feet, knees, toes), and its ragdoll moves the rest.
3. Two modes per figure: Skeletal (today) and Physics.
4. Animation on top of the physics: a powered ragdoll. The animation sets the joint targets, with a strength from exact to loose,
   overall and per body part.
5. Same-frame latency: physics runs in the frame of the input, before the pose goes to the GPU.
6. Later: soft bodies, deformation and jiggle.
7. Contact dents, with the pushed-in volume returned as a bulge. This is the user's own design: a sibling of the wardrobe collider
   that writes a hidden channel, still poses first.
8. All of it on one physics system of our own.

**Approach: ship value first, on one core from the first step.** The first two steps put new things on screen: dents against
props, then physics posing with a pull. The core grows only when a consumer needs it, and no consumer carries solver code of its
own:
- **Step 1** lays down the collision world, particles, the contact and volume constraints, the shared projections, and the
  still-pass lifecycle.
- **Step 2** adds rigid bodies, joints, pins, islands, the clock and sleep.
- **Step 7** takes the particle core out of dForce's solver and fixes its partition, as a step of its own.
- **Step 12** moves cloth onto the core.
- **Step 13** adds the GPU, in five parts.

## What is true today

**Posing**
- `PoseRig::setMany` clamps `Axis::value` alone (`figure/pose/pose_rig.cpp:224`), applies each bone it touches once, then runs
  `afterPose` once (`:211-238`).
- `setLocalTransform` turns a quaternion into channels (`:333-385`):
  - it takes the Euler form nearest the current value + driven, which in Physics mode would be the target (`:342-367`);
  - it subtracts what formulas add (`:376`, `:382`);
  - it skips moves under 1e-3° or 1e-4 cm;
  - it ends in a one-bone `setMany`, so the formulas run once per call.
- A bone is posed as `orient · E(total, order) · orient⁻¹`, where total = value + driven (`total` `:499-508`, `apply` `:511-518`).
  An axis the bone has no slot for still gets its driven value (`:501-506`; `pose_rig.hpp:57-59`).
- Locked and empty channels get no slot (`pose_rig.cpp:94-107`). `JointChannel::clamped` defaults to false
  (`figure/scene/graph.hpp:29-30`). The order's first axis is the twist axis (`graph.hpp:38`).
- **The formulas have more than one way in.** `afterPose` calls `driver->update()` (`figure/figure.cpp:233-236`).
  `MorphSet::setMany` and `runDriver` call it too (`figure/morph/morph_set.cpp:519-526, 620-623`), and so do pending dials
  (`src/fv_host_live.cpp:253`) and a clip's dials (`src/fv_host_scene.cpp:396-399`). `FigureDriver::update` already defers a
  nested call (`m_running`/`m_again`, `figure/pose/figure_driver.cpp:294-316`). The formulas' weights flush as they land
  (`figure_driver.cpp:415-416`, `morph_set.cpp:874-883`).
- Formulas read `PoseBone::posed()`, which is `Axis::value` (`pose_rig.hpp:68-72`; `figure_driver.cpp:223, 390`). The same
  `posed()` feeds:
  - the history (`src/fv_host_journal.cpp:352, 939, 994`);
  - an animation's "before" (`src/fv_host_scene.cpp:297`);
  - the wardrobe (`figure/figure_wardrobe.cpp:840-1052`).
- **The rest-moved flag is consumed.** `takeRestMoved` exchanges it (`pose_rig.cpp:494-497`), and `Figure::drain` uses it to
  rebind the skins (`figure.cpp:469-474`).
- **A bone's segment** is private inside `nearestBone` (`pose_rig.cpp:393-458`). It keeps every child end plus an `endPoint −
  center` tail and takes the nearest (`:430-450`), so a bone with several children has no single segment. `setCenterOffsets` moves
  `center` (`:648`) but not `endPoint`.
- **The bone gizmo** sends the drawn entity's new local rotation (`src/fv_host.cpp:515-522`), and `applyGizmoEdit` passes it to
  `setLocalTransform` (`src/fv_host_looks.cpp:77`).
- **The clip's clock** caps a frame at 0.25 s (`fv_host_scene.cpp:354`).
- Part groups come from `groupOf` (`pose_rig.cpp:43-67`). Pectorals are the only soft-tissue bones (from `physics-plan.md`, not
  yet checked on the user's library).

**Spaces**
- Every pass runs in the figure root's space, in centimetres: `inverse(worlds[root]) * worlds[mesh]`
  (`figure/wardrobe/collider.cpp:190-194`, `figure/dforce/dforce.cpp:345-349`).
- The figure's root node carries the centimetre-to-metre scale (`src/fv_host_figure.cpp:194-195`). It is fed as an entity under
  the prop's root entity (`src/fv_figure_feed.cpp:478, 513-515`). dForce's job space is `inverse(placed × rootWorld)`
  (`dforce.cpp:504`). `boneOffset`'s `inverse(world(figure.root))` is in metres (`src/fv_host_props.cpp:286`).
- Gravity is world down through the placement and the root (`dforce.cpp:498-508`), at 980 cm/s².

**Still passes**
- **`Collider`** (`figure/wardrobe/collider.hpp:47-107`):
  - a 120 ms debounce (`collider.cpp:20`), a generation and a pool job;
  - `owned` for meshes a simulation drapes (`collider.hpp:62`);
  - on the app thread, `prepare` skins the body and each item and runs `meshLimbs` and `morphedCage` per item
    (`collider.cpp:183-253`). `apply` runs `drapeDelta` (`:362-363`). The 18 ms pass (`docs/improvements.md:672`) was never split
    between them.
  - **It rewrites the channel whenever any vertex moves more than `kMinMove`, even when the result matches the last pass**
    (`:365-383`). `replaceCpuTarget` always marks the mesh dirty and flushes (`morph_set.cpp:318-347`), and a refined mesh then
    reports its whole cage (`:984-1009`).
- **`Dforce`** (`figure/dforce/dforce.hpp:61-183`) has its own copy of that lifecycle: a 400 ms debounce (`dforce.cpp:17`),
  generation, stale flag, pool job and GPU slices.
- **A finished pass never pokes another.** `moved` is built from `pump()` before any drain (`src/fv_host.cpp:685-698`).
  `dforce->changed` and `collider->changed` take only `moved` (`:712-713, 720-721`). So a dent written to the body today would not
  re-run the collider or a settle.
- **`morphedCage(mesh, except)`** sums the whole cage on the calling thread whenever there is an `except` or the mesh is dirty
  (`morph_set.cpp:277-297`). `morphedCageView` hands back the kept cage (`:299-305`).
- **Prop moves.** `movedProps` holds only gizmo moves and the view's camera (`fv_host.cpp:500`, `fv_host_props.cpp:611`). It is
  the scene patch's list, cleared every frame (`fv_host.cpp:780-792`) and on a snapshot (`fv_host_props.cpp:547`). `propSet` (the
  Transform panel, undo, redo) applies a transform without it (`:1072-1111`).
- **`SurfaceIndex`** sits in an anonymous namespace (`figure/wardrobe/bind.cpp:13-310`). It holds non-owning spans and a filter
  pointer (`:19-23`) and is rebuilt on every `bindToSurface` and `bindStrands` call (`:321`, `:352`). The bind cache's key hashes
  `wardrobe/bind.cpp` alone (`figure/CMakeLists.txt:13-18`, `bind_cache.cpp:96`).
- **`pushOut`** and **`smoothCorrection`** are in `figure/wardrobe/fit/collide.hpp:22, 43`. `smoothCorrection` is Laplacian steps
  on the correction, and it doesn't keep volume.
- **A conforming garment's `SurfaceBinding` is not dropped after wear.** The morph `Follower`'s projection closure keeps it alive
  (`figure/figure_wardrobe.cpp:892-898`). `WornItem` (`figure/figure.hpp:93`) has no handle on it.

**Which loads are figures**
- `Dforce` and `Collider` are built for any load with main meshes (`src/fv_host_figure.cpp:360-415`).
- A DAZ file with `bone` or `figure` nodes gets a rig (`figure/dson/rig.cpp:76-83`). The first such node that isn't a worn item
  becomes the main figure (`figure/dson/figure_loader.cpp:1046-1050`), along with its meshes (`:1594-1600`). So a rigged chair
  gets both today. Only unrigged DAZ props have no body.
- `identifyGeneration` reads a figure's generation (`figure/wardrobe/fit/generation.hpp`): bones only one generation has, then
  what the item says it was made for (its preferred base), then a conform target and the path (since 2026-11-08, wardrobe plan
  fix 0a).

**dForce**
- **The solver.** XPBD cloth:
  - `ClothModel` (`figure/dforce/solver.hpp:127`), built in `solver.cpp:593-894`;
  - `solveEdges` `:1285`, `collide` `:1368-1570`, `frame` `:1572-1644`, `settle` `:1742`;
  - the seam `ClothBackend` (`solver.hpp:214-254`);
  - the tether law, compliance per unit of inverse mass, so the sag is the same whatever the mass (`solver.cpp:32-38, 805`).
- **λ precision.** λ accumulates in double on the CPU (`solver.cpp:421, 1307-1311, 1353`) and in float on the GPU
  (`shaders/dforce_cloth.comp.slang:149, 178`).
- **Predict.** Damping and the 400 cm/s clamp act on absolute velocity (`solver.cpp:25, 1605-1615`).
- **Kinematic targets** are spread over the frame's substeps from t0 to t1 (`:1598`).
- **Reach links** run only in the stretch sweeps (`:1291`), five per substep (`SettleOptions::stretchSweeps`). They are up to
  about 35 cm long (`:43-44`). Without them the Kai Dress slid 99 cm; with them its hem drops 15 cm instead of 20
  (`improvements.md:654`).
- **The kinematic body** skins four renormalised influences, linearly (`skin.hpp:41-52`, `solver.cpp:971`). The drawn skin uses
  eight influences plus the dual-quaternion share.
- **A settle** runs simulated 1/30 s frames. Its 24-48 substeps are picked once from the motion (`plan`, `solver.cpp:921-938`;
  limits `:51`).
- **Defect 1: stiffness depends on frame rate.** A live step is the elapsed time within [1/60, 1/20] s, "in the same substeps"
  (`dforce.cpp:29, 747-749`; `improvements.md:655`), and `dt = seconds / n` (`solver.cpp:1574-1575`). So the substep length
  follows the frame rate, and the hem depends on the substep length. At 12 substeps instead of 24-48 it lands 10 cm lower
  (`improvements.md:651`).
- **Defect 2: drapes depend on core count.** There are `2 * (pool().size() + 1)` blocks over vertex ranges, with crossing edges
  run serially (`solver.cpp:562-567, 1335-1339`).
- **Who includes `solver.hpp`:** `strands.hpp:20` (strands need `SettleMesh`: `strands.hpp:65`, `strands.cpp:118`),
  `dforce.cpp:7`, `src/fv_dforce_gpu.hpp:55`, `tests/figure/test_dforce.cpp:14`, and `figure/tools/fv_parity.cpp:52`, which builds
  `ClothSim` and reads `ClothModel` edges for its stretch numbers.
- **Live modes.** Live and Live GPU are off the panel, and a scene saved in them settles. Their code and `dforce.mode` remain for
  tests and the harness (`improvements.md:651`). Tests that set Live are at `test_dforce.cpp:1397, 1490, 1869`; tests that set
  Live GPU through the fake backend at `:1841, 1910, 1947, 1979, 2016`. The slice test fakes `settleSome` (`:1632`). A scene
  restore falls back to Live on the CPU when the GPU solver is missing (`src/fv_host_scene.cpp:1006-1015`).
- **The GPU solver's dispatches.**
  - Each substep records:
    - an integrate;
    - one full sweep and five stretch sweeps, each one dispatch per colour plus one for the tethers;
    - then the hold and the velocities.
  - Every dispatch is followed by a full compute barrier (`src/fv_dforce_gpu.cpp:590-602, 604-617, 637-666`). The dress has 34
    colours (`improvements.md:654`), so that is about 100-150 dispatches a substep *est.*
  - Measured: 16-25 ms of GPU per simulated frame (`:651, 653, 798`).
  - **That this cost lies in dispatches and barriers rather than arithmetic is a hypothesis.** Nothing has timed it. The docs
    record other costs too, such as a collision walk that grew with the cube of the move (`:798`).
- **The GPU solver blocks the app thread.** It submits and waits there (`fv_dforce_gpu.cpp:581, 672`), in 50 ms slices
  (`dforce.cpp:25`). It lacks the CPU's contact rules and self-collision (`improvements.md:543`).
- **`Dforce::playing`** is the scene-wide `editAnimationControl().play` (`src/fv_host_figure.cpp:364`).

**GPU deform** (`src/scene_residency.cpp`)
- **Only refined meshes have a cage skin.** Refine tables exist only for meshes drawn from their cage
  (`src/fv_figure_feed.cpp:801-809`, `figure/mesh/mesh_build.cpp:1498-1500`), and `setMeshCage` refuses other meshes
  (`src/scene_retained.cpp:281`).
- **The chain scratch.** `refineChains` (`:556`) gives every chain one shared scratch buffer, rewritten chain by chain with a
  barrier between them (`:580-584`).
  - The posed cage exists only there. It is skinned from the morphed cage with eight influences and dual quaternions (`:596-626`);
    the barrier follows at `:627`.
  - The levels read it from `:629`. Stencil offsets bind only on the last level (`:642`).
- **One consequence.** A `drapeDelta` channel and a posed displacement of the same shape give the same posed cage, exactly at cage
  vertices (`figure/dforce/skin.hpp:9-10`). From there both are refined alike.
- **The stencil shader.** With no row starts it copies and adds no offset (`shaders/stencil.comp.slang:21-26`). Offsets turn by
  `frameX`/`frameY` (`:35-51`).
- **When things run:**
  - a skin runs again only for a changed pose, base or morph (`:2742`);
  - `syncDeforms` returns early when no morph or skin runs (`:2751-2752`);
  - the sync returns early when nothing changed (`:3044`);
  - a settled mesh is woken in `wakeWhatChanged` (`:1483-1508`);
  - `syncVertices` then `syncDeforms` (`:3109-3112`).
- **BVHs.** A far-moved BLAS is rebuilt only through `syncVertices`' `reshapedFar` (`:403, 3328`). While moving, BLASes are only
  refit (`refitsBeforeRebuild` 0, `src/scene_residency.hpp:124-126`).
- **`rs::GpuBackend`** (`src/scene_gpu_backend.hpp`):
  - the only compute entry is `dispatchDeform` (`:378`);
  - it has `retire` (`:279`), `createBuffer` (`:286`) and `upload(dst, offset, bytes)` (`:293`);
  - no buffer usage is host-readable (`BufferUsageBits`, `:60`).
- **`RetainedScene`:**
  - `setMeshCage` compares and copies the whole cage (`src/scene_retained.cpp:277-292`). There is no sparse vertex upload.
  - `SceneChanges` has no displacement set (`src/scene_retained.hpp:518-531`).
  - `setLocal` marks a transform dirty even for an identical value (`scene_retained.cpp:463-472`).
- **`setLiveMeshes`** covers only the selected figure and runs once a second (`src/fv_host_live.cpp:180-191`).

**Frame and the still**
- **Frame order** in `FvHost::onUpdate` (`src/fv_host.cpp:606-752`):
  1. queued work (`:628-640`);
  2. compose;
  3. input and the gizmo (`:668`);
  4. pending morphs (`:672`);
  5. figure animation (`:674`);
  6. the memory watch (`:675`);
  7. per figure: pump (`:684`), dForce and the collider (`:699-732`), then the applies (`:733-752`).
- **The renderer** records that frame afterwards, under a "Retained sync" GPU timer (`src/renderer_scene.cpp:571`).
- **The app's still:**
  - `playing()` reads only the animation topic (`src/lib/state/native.svelte.ts:140`);
  - the refine waits while it is true (`src/lib/native/rtx.ts:379-380`);
  - the still begins 400 ms after the last change (`rtx.ts:21`).

**Files, wire, build**
- **The scene file** has `SCENE_VERSION` 2 and no protocol number (`src/lib/scene/sceneFile.ts:19, 89-100, 117`). An absent field
  leaves the renderer's default (`:56-57`). A saved `dforceMode` other than settle is dropped (`:159-160`).
- **The journal.** The pose scope records `posed()` (`fv_host_journal.cpp:352`). `wardrobe.collision` records `{on}` (`:392-393`).
- **`features.dforceGpu`.** It is documented on the session topic (`src/lib/native/props.ts:6`) and read by the app
  (`native.svelte.ts:155-158`) and by `scripts/dforce-compare.py:156`, whose default modes are `live,gpu` (`:112`).
- **The job pool** is one FIFO queue, and `parallelFor`'s caller takes chunks too (`figure/jobs/pool.hpp:47-62`).
- **Build:**
  - `fv_figure`'s include directories are PUBLIC (`figure/CMakeLists.txt:9`);
  - the host test target lists `src/fv_host*.cpp` one by one (`tests/CMakeLists.txt:196-206`) and has no `NVSHADERS_DIR`;
  - the shader-as-C++ tests are an executable of their own, because the BSDF header needs GLM's swizzles (`:331-337`);
  - the build is MSVC (`CMakeLists.txt:243`), and nothing in the tree calls `_set_FMA3_enable`.

**Measured**
- G9 body cage: 25,182 vertices.
- Collider pass: 18 ms on the app thread, not split into prepare and apply (`improvements.md:672`).
- **Bone drag:**
  - `driver.run` 0.18 ms, which was 0.95 before the index lookups (`improvements.md:581`). The 0.9 ms at `:900` is stale.
  - the reconcile 0.50 ms of GPU time (`docs/pipeline-roadmap.md:251`);
  - a GPU frame of 26.6 ms at 36 fps (`:52`).
- **Dial frame on dressed Mirel** (`improvements.md:271-279`):
  - host update 1.9 ms. Of that, "input and morphs" is 1.1, with `driver.run` 1.0, which includes the morph flush's 0.5.
  - renderer vertex sync 0.8 ms, of which the body cage's upload is 0.7. A sparse upload is listed as left to do (`:279-280`).
- **A DAZ clip's frame cost on a dressed figure was never measured** (`improvements.md:580`).
- Turning a head with a heavy hair: about 9 ms of GPU posing, refining and refitting (`docs/scene-memory-plan.md:33`).
- **dForce GPU settle:** 0.78 s of work, 0.60 s of it waiting, 1.24 s in all at the harness's 10 fps. A frame takes 21-25.6 ms,
  and a jump frame about 530 ms (`improvements.md:651, 653`). The same settle on the CPU takes 11.5 s.
- CPU live cloth: 33 ms a frame at 11k vertices, synthetic, on 4 cores (`:802`).
- Frames are 18-35 ms and GPU-bound.

**VaM** (`ispinox.Bachelorette_1_Ext.2.var`, inspected 2026-11-04)
- **Clips.** AcidBubbles Timeline clips: 21 per character, the main ones 120-125 s long.
- **What a controller carries:**
  - `hold` and `link`: Position and Rotation Spring, Damper and MaxForce;
  - `comply`: Spring, Damper, Threshold, Speed and JointDriveSpring, but no MaxForce;
  - `jointDrive`: Spring, Damper, MaxForce, and X, Y and Z targets;
  - a mass of its own: hand 1, thigh 2, chest 2, elbow 0.3, toe 0.1, hip 4.
- **What the scene records.** It writes these settings on every controller, defaults included (`complyPositionSpring` on all
  1,176). `jointDriveSpring` 0 with a non-zero damper appears 168 times.
- **VaM's bodies are Genesis 2.**

## The design

### Seven rules
1. **One library.**
   - `figure/physics/` joins `fv_figure` through its glob (`figure/CMakeLists.txt:3`). It stays Vulkan-free and is tested with
     gtest.
   - Projections are written once, as shared `.h.slang` functions.
   - `${NVSHADERS_DIR}` becomes a PUBLIC include of `fv_figure`.
   - The GPU host side lives in `src/fv_physics_gpu.*` and `shaders/physics_step.comp.slang`.
2. **One data model:** particles, rigid bodies, typed constraint tables and islands. A consumer is a builder plus a driver, and no
   consumer owns solver code.
   - Strand hair included: its follow-the-leader step is one of the core's constraint kinds (Decision 12).
3. **One collision world:** shapes with a transform into the body's space, each queried in its own space.
4. **One step a frame, in phases:**
   - rigid islands, then skin targets, then particle islands;
   - each island has a fixed substep length, with the remainder carried to the next frame;
   - kinematic sources are sampled on the solver's own timeline;
   - settles keep simulated 1/30 s frames.
5. **Partitions are fixed when a model is built,** never from the thread count. The same binary gives bit-for-bit the same steps
   at any thread count on one machine.
   - Serial reductions run in a fixed block order.
   - Equality across machines isn't promised. MSVC's CRT picks FMA3 paths for `exp`, `sin`, `cos` and `atan2` per CPU, so the last
     bit can differ.
6. **One sleep rule,** with constants per kind and velocity thresholds over simulated time. An asleep island writes nothing and
   dispatches nothing.
7. **One output path per kind of result:**
   - the pose goes to the rig's physical layer;
   - still results go to hidden morph channels, through `ChannelWriter`;
   - per-frame mesh results go to a GPU displacement after the skin;
   - live cloth bakes on sleep, and moving contact crossfades into the still pass. Flesh decays to the skinned shape and leaves
     nothing to bake.

### Module layout
```
figure/physics/
  model.hpp            particles, bodies, constraint tables, islands, World
  kernels/*.h.slang    records and projections, shared with the GPU
  solver.*             step, schedules, clock, timeline, partitions, sleep
  collide/             surface_index, tri_grid, shapes, rules, filters, cage_graph, sdf
  pass.*  write.*      StillPass, ChannelWriter
  rig/ contact/ flesh/ cloth/ hair/ vam/     builders and drivers only
src/fv_host_physics.cpp      the host's phase, feed and commands
src/fv_physics_gpu.*, shaders/physics_step.comp.slang   from step 13
```
- `skin.*` moves from `figure/dforce/` into `figure/physics/` at retirement, and `dforce/skin.hpp` forwards to it until then.
- `collide/surface_index.{hpp,cpp}` join the bind cache's hash (step 1).

### Space
- **Each figure's islands solve in its root space,** in centimetres, as dForce, the collider and contact already do.
- **Moving a figure's placement** moves its islands rigidly, at no cost.
- **The frame's own acceleration** can enter as a pseudo-force (−a), so a figure carried by the gizmo jiggles. It is off at first,
  for parity (Decision 7).
- **Props and other figures** enter through `toBody = inverse(world(feed->entityOf(loaded.root))) × world(entity)`. That is
  `inverse(placed × rootWorld) × world(entity)`, the space dForce uses (`dforce.cpp:504`), with the root's centimetre scale
  included.
  - `inverse(world(Prop::root))` alone would give metres and leave out the root node.
  - A prop with non-uniform scale falls back to a transformed copy, as the contact design says.
- **Two figures** meet through their relative similarity transform. A pair whose transform isn't a similarity doesn't interact,
  and a notice says so.

### Data model (`figure/physics/model.hpp`, arrays laid out by field, POD)
- **Particles:**
  - x, previous x, v;
  - inverse mass w (0 = kinematic);
  - radius/offset, friction, damping rate, layer;
  - flags (collides, self, damped relative to its target);
  - owner (island, mesh, cage vertex).

  These are dForce's per-vertex arrays (`ClothModel`).
- **Rigid bodies:**
  - p, q, their previous values, v, ω;
  - inverse mass, and inverse inertia, diagonal in the body's principal frame;
  - a capsule, or a two-capsule compound for a torso body, in that frame;
  - the PoseRig bone, the part group, a filter mask, and joint frames stored relative to the principal frame.
- **Constraint tables.** Each row has a compliance α and a λ. On the CPU, λ is a double.

| Kind | What it holds | dForce today |
|---|---|---|
| Distance | a, b, rest, kind (stretch, shear, bend, reach, leader), pull-only, buckling; a leader row moves only b, the tip side (follow-the-leader) | `Edge` (`solver.hpp:111`); a strand's chain (`strands.hpp:4`) |
| Attach | particle → a skinned target or a body point, max distance, back stop along the target normal | the tether, with no maximum (`solver.cpp:32-38`) |
| DisplacementVolume | particles S, weights w̃ᵢ, reference Aᵢnᵢ and sᵢ, a target; C = Σ Aᵢnᵢ·(xᵢ − sᵢ) − target | none |
| Contact (made each pass) | particle–triangle, particle–capsule, capsule–capsule, capsule–triangle, capsule–plane; gap, side, friction, rolling resistance, allowed overlap, cached feature | `collide`, `holdContacts` |
| Joint | bodies a, b; anchor at `JointData.center`; frame `orient`; the bone's order; one inequality per boxed axis; a drive (target, α, damping, maxForce, gravity feed-forward) | none |
| Pin | a body point (or particle) → target position and/or rotation; α, damping, maxForce | none |

- **Islands:**
  - The kinds: a figure's ragdoll, its secondary bodies, its soft lobes, a cloth job, and a still pass's short-lived world.
  - Each holds:
    - its space;
    - its schedule;
    - its substep length h;
    - its partition;
    - its sleep constants and state;
    - its kinematic source: the last two frame poses with their times (skin matrices swept as screws by `sweepAt`,
      `solver.hpp:169`, and skinned target positions).
  - Islands that touch are merged for a frame (see Collision world).
- **The schedule is data:** per substep, a list of (constraint group, sweeps).
  - **Cloth's** is today's loop (`solver.cpp:1617-1632`):
    - every group except the reach links × `iterations`;
    - length-only × `stretchSweeps`;
    - the hold with grip;
    - on a collision substep: contacts, one full sweep, then the hold without grip.
  - **A static schedule** has no integration and α = 0. It is plain PBD projection, and the still passes use it.
  - **Strands'** keeps today's order in `strands.cpp`: the leader rows root to tip in one pass, then the colliders. Only the order
    is the strands' own; the projection is `projectDistance` with the root side held.
- **Damping and force limits** follow XPBD:
  - damping γ = αβ/h (Macklin 2016);
  - a force limit |λ| ≤ F_max·h² per substep;
  - a damper with no spring (α = ∞) is a velocity-level damper in the velocity pass;
  - units: 1 N/m = 10³ dyne/cm, 1 N = 10⁵ dyne, 1 N·m = 10⁷ dyne·cm, 1 kg = 10³ g.

**One volume constraint for the bulge and for flesh.**
- The constraint is C = Σ Aᵢnᵢ·(xᵢ − sᵢ) − target, with gradient Aᵢnᵢ.
- One projection at α = 0 moves each particle by Δxᵢ = −w̃ᵢAᵢnᵢ·C / Σⱼ w̃ⱼAⱼ².
- **The contact bulge:**
  - weights w̃ᵢ = f(rᵢ)/Aᵢ, where f is the geodesic falloff;
  - starting at C = −βV, this gives hᵢ = βV·f(rᵢ)/Σⱼ Aⱼf(rⱼ), so Σ Aᵢhᵢ = βV, the design's bulge exactly.
  - The still pass projects it again after smoothing, because `smoothCorrection` doesn't keep volume.
- **Flesh:**
  - one constraint per lobe (each breast, each glute, the belly, each thigh), split at the midline, so pressing one breast doesn't
    inflate the other;
  - sᵢ is the skinned position, w̃ᵢ the particle's own inverse mass;
  - the target is 0, or −(1 − β)·V_dent while moving contact presses the lobe, which is the still pass's equilibrium (step 11).
- One function (`volumePartial`) and one test cover both.

### Shared projections (`figure/physics/kernels/*.h.slang`)
- **What they hold.** Plain records (scalar layout, 12-byte `float3`) and pure functions:
  - `projectDistance`, `projectAttach`, `volumePartial`, `closestOnTriangle`, `integrate`, `jointAngular`, `eulerRateInverse`.
- **λ's type** is a typedef, `PHYS_LAMBDA`: double in C++, float in Slang. The CPU keeps today's precision (`solver.cpp:421`), and
  the GPU keeps its own (`dforce_cloth.comp.slang:149`).
- **On the CPU.** The C++ includes them through `nvshaders/slang_types.h`, which pulls in only glm
  (`native/nvpro_core2/nvshaders/slang_types.h:26-49`). `shaders/dforce_cloth_io.h.slang:28` relies on this today, and C++ already
  includes nvshaders' Slang functions (`src/tinygltf_utils.cpp:40`, `src/hdr_output.cpp:28`).
  - The kernels use no swizzles, since `fv_figure` doesn't define GLM's (the BSDF tests need a separate executable for exactly
    that, `tests/CMakeLists.txt:331-337`).
- **Build changes:**
  - `fv_figure` gains `${NVSHADERS_DIR}` as a **PUBLIC** include. Public physics headers include the records, so the exe, the
    tests and `fv_parity` all need it.
  - The shader flags gain the renderer root (`CMakeLists.txt:479`).
  - The glob takes only `.cpp` and `.hpp`, so nothing compiles the headers on their own.
- **Who does what.** The CPU loops over the functions and is the reference. The GPU wraps them in entry points. So step 13's
  kernels are unit-tested on the CPU.

### Solver (`figure/physics/solver.*`)
XPBD with small steps (Macklin 2016; Müller et al. 2020 for rigid bodies).

**Each substep:**
1. **Predict, per kind:**
   - **cloth:** today's rule, kept for parity. Gravity, damping as exp(−rate·h) on the velocity, and a 400 cm/s clamp
     (`solver.cpp:1605-1615`).
   - **flesh and moving contact:** damping and the 400 cm/s clamp act on v − v_target, where v_target is the target's velocity at
     that substep. A lobe moving with its skin is neither damped nor clamped.
   - **rigid bodies:** no damping on absolute velocity. A safety cap of 3,000 cm/s and 50 rad/s *est.*, so a fall from standing
     (head about 560 cm/s) and a fast kick keep real time. Damping acts on joint-relative angular velocity, in the velocity pass.
2. Move kinematic particles and bodies to the substep's own time.
3. **Run the schedule, in this order:**
   1. drives and pins;
   2. joint anchors and limits;
   3. attachments, distance, volume;
   4. contacts.

   Limits and contacts are at α = 0 and come last, so they have the last word. The Pull's pin is compliant with a force limit, so
   it can never undo a limit.
4. Take velocities from positions, and ω from Δq.
5. A velocity pass for friction, rolling resistance and joint damping.

**Clock: a fixed h per island, with the remainder carried.**
- A frame takes n = ⌊(elapsed + carry)/h⌋ whole substeps and carries the rest.
- Elapsed time is clamped to 1/20 s (`dforce.cpp:29`). A clamped frame's extra motion is a re-placement, not speed: each particle
  and body moves by its target's displacement over the unsimulated time, with its velocity untouched. A hitch slows the motion but
  doesn't kick the flesh or the cloth.
- **The values of h:**
  - ragdoll 1/600 s *est.*;
  - flesh 1/480 s *est.*;
  - live cloth: its settle's own substep length (1/30 s divided by the 24-48 substeps its `plan` picked), fixed for the island's
    life, so live and settled cloth have the same stiffness.
- **Settles are unchanged:** simulated 1/30 s frames with substeps picked from the motion.
- The clock is injectable, as `Dforce::clock` is today (`dforce.hpp:72`). Tests, export and VaM run on a fixed clock.

**Kinematic sources on the solver's timeline.**
- Each island keeps the last two frame poses with their times. A substep evaluates its target at its own absolute time, lagging by
  at most one h. So the target velocity doesn't jump when n alternates between 10 and 11.
- Bones are swept as screws (`sweepAt`).
- Flesh targets are interpolated per vertex between the two skinned frames. Where a bone turned more than 10° in the frame *est.*,
  its vertices are re-skinned at the substep times from screw-swept matrices instead, because a chord would shorten a turning
  limb.

**Partitions:**
- **CPU.** The block count is fixed from the model: min(64, max(1, nv/256)) *est.*, over vertex ranges, replacing
  `solver.cpp:564`. That gives 43 blocks on an 11k skirt.
  - They run under `jobs::parallelFor`, where the calling thread takes chunks too (`figure/jobs/pool.hpp:56-62`). The result is
    the same at any thread count.
  - Crossing edges run after the blocks, serially.
  - Frame physics submits its chunks at the front of the pool's queue (a priority lane), so a still pass's chunks don't hold it
    up.
- **GPU.** Clusters and colours are stored in the model at build.
- **Bodies.** A figure's rigid bodies, about 20-26, run serially.

**One-way coupling within a frame:** rigid bodies first, then skin targets from the new pose, then particles. Nothing made of
particles pushes bones; cloth never did.

**Joint limits: DAZ's Euler box, with true gradients.**
1. Take R = orient⁻¹ · q_parent⁻¹ q_child · orient.
2. Convert it to Euler in the bone's order, in the form continuous with the last physical value, not the target.
3. Box each axis:
   - a clamped axis: [min + driven, max + driven], where driven is what the formulas added at their last run (`PoseBone::driven`);
   - a locked or absent axis: [driven, driven], since `total()` adds driven there (`pose_rig.cpp:501-506`);
   - an axis that isn't clamped: a range from a small anatomical table, and the build reports which axes used it.
4. Each violated bound is an XPBD inequality C_k = θ_k − bound, at α = 0. Its angular gradient is row k of the inverse Euler-rate
   map (`eulerRateInverse`), not the Euler coordinate direction. So a load pressed into a limit doesn't slide along it.
5. Within 5° *est.* of the gimbal (the middle axis at ±90°), that inverse is regularised (damped least squares), so corrections
   stay bounded. Elsewhere the box is exact.

`setMany` clamps `Axis::value` alone (`:224`), and the write-back subtracts driven (`:376`). So this box is what keeps the reached
pose a value the channels can hold. A bare [min, max] box would let the clamp cut the reached pose wherever formulas add to a
ragdoll bone, such as a G8 collar.

**Drives:**
- **The target** is `orient · E(value + driven, order) · orient⁻¹` (`pose_rig.cpp:511-518`).
- **Strength means the same sag at every joint.** α_j(s) = α(s) / (m_j·g·ℓ_j):
  - m_j is the mass the joint carries (its subtree), and ℓ_j the reach from the joint to that mass's centre in the target pose;
  - α(s) = α₀((1 − s)/s)⁴, the tether law's shape, tuned by eye;
  - dForce's tether is normalised by mass the same way (`solver.cpp:32-38, 805`). Without it, a shoulder carries about 100× a
    wrist's load, and no α₀ makes Hold 0.8 still at one and loose at the other.
- **Gravity compensation.**
  - Each drive also carries the static torque that holds its subtree against gravity in the target pose, worked out once a frame.
    It acts as a feed-forward inside the drive, clamped with it by maxForce. The hip pin carries the body's weight the same way.
  - So the equilibrium is the target exactly, and Hold sets only how far a push (a pull, a contact, a clip's acceleration) moves a
    part.
  - At s = 0 there is no drive and no feed-forward: a limp ragdoll.
- **s = 1** is a hard drive (α = 0). While nothing else acts on a part (no pull, pin or contact on its bodies), it is posed
  kinematically instead, which gives the same result at no cost and sleeps at once. So the top of the slider doesn't jump.
- The hip also has a positional drive.

### Collision world (`figure/physics/collide/`)
- **Shapes:**
  - **`TriangleSet`, static (props):**
    - triangles in model space, with a persistent `SurfaceIndex` that owns its arrays (shared pointers) and takes its filter per
      query;
    - built once per `tinygltf::Model` on the pool and shared by duplicates;
    - closed-island flags and bounds.
  - **`TriangleSet`, moving:** a posed cage, indexed per pass on the CPU, or by a 2 cm `TriGrid` for particles (`solver.cpp:112`).
    On the GPU, a grid built each frame by counting sort.
  - **`Capsule`** (or a compound) on a rigid body; **`Plane`** for the ground.
  - **`Sdf`:** strand hair's `DistanceField` (`figure/dforce/strands.cpp:115`).
- **Every shape carries** `toBody`, bounds, layer, offset, friction and softness. Queries run in the shape's own space, so a sofa
  is indexed once.
- **Rules:**
  - Inside means: the closest point, plus `pushOut`'s rule that the point lies on the face and not past its edge. Closed islands
    add ray parity, and there is a depth cap.
  - Layers are dForce's: the body at `kBodyLayer` (`solver.hpp:88`). Cloth keeps dForce's contact rules as they are
    (`solver.cpp:1368-1570`).
  - On the GPU the winning contact is picked by (distance, triangle id), so the result doesn't depend on thread order.
- **Body pairs:**
  - Only parent and child never collide. Siblings do: both thighs, the collars, collar and neck.
  - A pair that overlaps in the target pose, at entry or after a target change, keeps that overlap as an allowed penetration that
    only shrinks as the pair separates. Entering Physics seated or in an A-pose then moves nothing, and a target inside another
    capsule doesn't fight a contact.
  - Capsule–plane and capsule–triangle contacts have rolling resistance, a torque limit proportional to the normal force *est.*,
    so a slump comes to rest.
- **Merged islands.**
  - Islands whose grown bounds overlap at a frame's start (two ragdolls, mostly) are merged for that frame into one solve, in the
    root space of the figure with the lower prop id.
  - The other figure's state goes through the relative similarity: lengths ×s, masses ×s³, and the first figure's gravity for
    both.
  - Their constraints interleave in every substep, so the result doesn't depend on which figure is first.
- **`CageGraph`:**
  - edges from the cage's polygon loops (`figure/mesh/mesh_build.hpp:167-169`);
  - vertex areas and normals;
  - a bounded geodesic Dijkstra.

  The bulge, flesh and cloth builds share it.
- **The feed** is a host callback that returns `ColliderRef{set, toBody, softness, owner}`, called on the app thread, in the
  `Collider::settings` pattern (`collider.hpp:57`).
  - It keeps each prop's last world matrix, bounds and shown state, and diffs them every frame. That is what pokes, not
    `movedProps`.
- **Cloth's body.** Until step 13c, cloth collides with dForce's own kinematic body (four influences, linear), for parity. In 13c
  it moves to the drawn skin plus the flesh displacement at the same substep.

### Still passes: `StillPass` and `ChannelWriter` (`pass.*`, `write.*`)
- **`StillPass`** is the lifecycle `Collider` and `Dforce` each wrote:
  - changed / poke / pokeNow;
  - a debounce: 120 ms for contact and the collider, 400 ms for cloth;
  - a generation, a stale flag the job polls, the pool job;
  - busy / version / cancel;
  - `after(upstream)`: it doesn't start while an upstream pass is scheduled or busy.
- **`ChannelWriter`:**
  - `drapeDelta` (`skin.cpp:325`), then `mesh::target`, then `replaceCpuTarget`;
  - weight 1; nothing under `kMinMove` 0.001 cm; weight 0 when off (`collider.cpp:350-406`);
  - **new: it compares the new deltas with the channel's current target (`MorphSet::cpuTarget`) to within `kMinMove` per vertex,
    and skips the write when they match.** Today's collider doesn't do this (`collider.cpp:373-383`), and every write flushes the
    whole refined cage (`morph_set.cpp:318-347, 984-1009`).
  - The inverse skin runs in the pool job, so only `replaceCpuTarget` stays on the app thread.
- **Pokes between passes.** The host builds them, since nothing does today (`fv_host.cpp:685-721`):
  - when contact writes, the host calls `collider->changed({body}, false)` and `dforce->changed({body}, false)`;
  - the collider and `Dforce` wait while contact is scheduled or busy, through `waitWhile` callbacks in the `owned` pattern
    (`collider.hpp:62`);
  - a pass's own write never pokes itself, and the garment writes of the collider and dForce poke nothing, so nothing loops.
- **Who uses them:**
  - Contact uses both from step 1, so there is no third copy.
  - The `Dforce` driver moves onto them in step 15, when it becomes `physics::Cloth`.
  - `Collider` moves the next time it changes for its own reasons, under its 7 `Collider.*` tests. Step 1 adds only its
    `waitWhile`.

### Consumers

| Consumer | Builder emits | Runs | Result goes to |
|---|---|---|---|
| Contact, still | body particles near colliders, Contacts, a DisplacementVolume per patch, a smoothing stage, the volume again; static schedule | `StillPass` on the pool | `contact:<body>` |
| Ragdoll | bodies, capsules, Joints, Pins (hip, pull) | scene step, app thread | the PoseRig physical layer |
| Powered ragdoll | Joint drives toward the target pose, α per part, gravity feed-forward | same | same |
| Secondary bones (pectorals) | bodies on drives to the chest, in either mode | same | same |
| Flesh, jiggle | lobe particles, Attach to the skin, Distance on `CageGraph` edges, DisplacementVolume per lobe | scene step, CPU, then GPU | displacement; 0 at rest |
| Contact, self (still) | body particles, limb-filtered self Contacts meeting at the midpoint | the contact `StillPass` | `contact:<body>` |
| Contact, moving | flesh particles' Contacts; the lobe volume at −(1 − β)·V_dent; the still pass's smoothing | scene step | displacement; crossfaded into the still pass at rest |
| Cloth | `ClothModel::build` ported: particles, Distance ×4 kinds, Attach tethers, the body `TriangleSet` | Settle: `StillPass`; Live: scene step | Settle: `dforce:<mesh>`; Live: displacement, baked on sleep |
| Strand hair | strand particles, leader Distance rows root to tip, the world's colliders and its `Sdf` | `StillPass` | as today |
| VaM clips | Pins and drives keyed over time | scene step | the physical layer |
| Rain (step 17) | none of the core's: drops on the posed cage, walked across its edges | `StillPass` on the pool | the skin's materials' water, not the mesh |

**Contact and Physics are built only for Genesis figures** (`identifyGeneration` on the main rig's bones). A rigged DAZ prop keeps
today's `Dforce` and `Collider`, gets no dent and no ragdoll, and is a collider from step 3.

### The physical layer in PoseRig
- **The data.** `PoseBone` gains absolute `physical[kind][axis]` values and a `physicalOn` flag. They are set by
  `PoseRig::setPhysical(values)`:
  - all or nothing, as `setDriven` is (`pose_rig.hpp:152`);
  - only bones whose total changed are re-posed.
- **`PoseBone::shown()`** is `physical` when `physicalOn` is set, and `value` otherwise.
  - `total()` uses `shown()`, so `apply` poses the physical pose.
  - `FigureDriver::base` and `run` read `shown()` (`figure_driver.cpp:223, 390`), so JCMs and twist bones follow physics.
- **`posed()` stays `Axis::value`.** The history, an animation's "before" and the wardrobe keep reading the target. So the Pose
  tab, presets, animation, history and the scene file become the motors' targets without change. The gizmo needs one change
  (below).
- **`FigureDriver::Hold`** is a scope over the formulas.
  - While it is held, `update()` only marks itself pending, as its nested call does today (`figure_driver.cpp:294-316`), and the
    closing scope runs it once. This catches every way in: `afterPose`, `MorphSet::setMany` and `runDriver`
    (`morph_set.cpp:519-526, 620-623`).
  - For a figure in Physics the host opens it before the queued work (`fv_host.cpp:628`) and closes it in `stepPhysics` after
    `setPhysical`.
  - A call that needs the results at once (`MorphSet::settled`, a wear, a restore) runs the pending update then and there, and the
    hold stays open.
- **`channelsFor(bone, q, position, near)`** is factored out of `setLocalTransform` (`:338-383`) as a pure function, with driven
  subtracted. It takes the Euler branch nearest `near`: the last physical value for the write-back, the target for an edit.
- **`PoseRig::restVersion()`** is a counter that `setCenterOffsets` bumps where it sets the rest-moved flag. Physics compares it
  to rebuild capsules. `takeRestMoved` stays the skins' alone (`figure.cpp:472-473`).
- **`foldPhysical`** copies `physical` into `value` for every bone and clears the flag.
- **`segmentOf(bone)`** comes out of `nearestBone`:
  - the end comes from the child joints;
  - for a leaf, it is the end point moved by the bone's own centre offset (`endPoint − centerBase + center`), because
    `setCenterOffsets` doesn't move `endPoint` (`:643-649`);
  - a bone with several children (hip, chest) returns them all, for the torso fit.
- **The gizmo in Physics mode.** `applyGizmoEdit` turns the edit into a delta against the bone's shown local rotation, the
  physical pose the drag started from. It applies that delta to the target: target′ = Δ·target, then `channelsFor` with near =
  target. So a drag on a sagging bone moves the target by the drag alone.
- **Bend and twist bones.**
  - A G8 bend-and-twist pair is **two bodies with a hinge** at the twist bone's centre, about its first axis. Each body maps to
    its own bone's channels, so the round trip is exact.
  - G9's twist bones stay with their formulas, and their vertices count toward the limb's capsule.
- **History and restore.**
  - `physics.restore {prop, mode, physical, asleep}` is a host-only op that the journal and `sceneRestore` both use.
  - Leaving Physics is one journal entry. Its before-state holds the mode, the targets and `physical`, so undo shows the pose the
    user saw.
  - `sceneRestore` applies it after the pose and before contact and dForce, in the restore order (`fv_host_scene.cpp:654`).

### Write-back paths
1. **Pose.** One `setPhysical` per awake figure per frame.
   - Changes under 1e-3° or 1e-4 cm are skipped.
   - An asleep figure makes no call at all, since `setLocal` dirties even an identical value.
2. **Stills.** Through `ChannelWriter`: `contact:<body>`, `dforce:<mesh>`, `collide:<mesh>`. A result that matches the channel
   writes nothing.
3. **Per frame.** A displacement per cage vertex, in posed mesh-local centimetres (simulated minus skinned).
   - **On a refined mesh:** added out of place after the cage skin's barrier (`scene_residency.cpp:627`) and before the levels
     (`:629`). It is a stencil pass with no row starts and no columns, computing out = base + offset per row: about three lines in
     `stencil.comp.slang` and the fake backend.
   - **On an unrefined mesh (from step 9):** added after the plain skin. It is a gather of the cage displacement through a
     drawn-to-cage index, one row per drawn vertex.
   - **From the CPU:**
     - `RetainedScene::setMeshDisplacement(MeshId, span<const float>)` skips an identical span, as `setMeshCage` does;
     - it records `SceneChanges::displacements`;
     - the whole buffer goes up through `GpuBackend::upload`: 25,182 × 12 B = 302 KB for the body.
   - **No readback and no morph flush.**
4. **Live cloth bakes on sleep.**
   - It reads its positions back once and writes `dforce:<mesh>` through `ChannelWriter`.
   - On a refined mesh the channel gives the same posed cage as the displacement (see What is true today), so the swap shows
     nothing. A test pins it.
   - The channel and the zeroed displacement land in one sync, through `syncVertices`, so `reshapedFar` rebuilds a far-moved BLAS
     before the still begins.
5. **Moving contact crossfades.**
   - At rest the still pass writes `contact:<body>`.
   - The channel's weight goes 0 → 1 while the displacement goes 1 → 0, over 0.25 s *est.*
   - Linear skinning makes that a linear blend of the two shapes. It costs one flush a frame for about 8 frames.
6. **Flesh bakes nothing.**
   - It simulates only how far it strays from the skinned pose, so it decays to 0.
   - At sleep it is snapped to 0 under 0.01 cm. A forced sleep fades it over 0.25 s *est.*

### Frame order (`src/fv_host.cpp`)
1. **Before the queued work,** a `FigureDriver::Hold` opens for each figure in Physics. Queued `pose.set` and presets, the gizmo,
   pending morphs and animation then write targets with the formulas held.
2. **`FvHost::Impl::stepPhysics()`**, new, between `:674` and `:675`. It runs under `timePhase("frame: physics")` with a
   `DialTiming` entry:
   1. gather placements, gravity, prop worlds (diffed, as in Collision world), and the frame's time;
   2. step rigid islands, merged where they touch;
   3. `setPhysical`, then the holds close: the formulas run once, their weights flush (`morph_set.cpp:874-883`), and the nodes
      move now;
   4. CPU skin of the lobe vertices at the new pose, from `morphedCageView` (the kept cage, no sum), with 8 influences plus the
      dual-quaternion share (`skin.hpp:41-52`);
   5. step CPU particle islands on the priority lane, then `setMeshDisplacement`;
   6. GPU islands, from step 13, record their inputs to the retained scene.
3. **The per-figure loop** from `:676`. Pump and drain take the pose.
   - The still passes run in this order: contact, dForce or cloth, the collider (`:699-732`).
   - A contact write pokes this figure's collider and dForce, which wait for it.
   - Each figure's edit changes (`moved` and the moved nodes, which never include a drained pass write) are kept. After the loop
     they poke the contact of overlapping figures.
   - Then the applies.
4. **`Residency::sync`.** From step 13, GPU islands run inside `syncDeforms`:
   - after the packs, morphs and plain skins, and before `refineChains` (`:2840`);
   - both early returns (`:2751-2752` and `:3044`) also wait for awake GPU islands;
   - a GPU timer section of their own, beside "Retained sync".

Everything lands in this frame's command buffer, so there is no frame of lag.

### Modes, "driven" and sleep
- **Skeletal (the default)** is today's behaviour. Secondary bones, flesh and contact may run, following the skeleton.
- **Physics:**
  - the ragdoll owns the body bones, and every pose input sets targets;
  - the viewport has a Pull tool;
  - fingers, toes, the face, the eyes and formula-driven bones stay with their channels;
  - **entering** starts the bodies at the current pose with no velocity, with `physical` = `value`. Gravity compensation and the
    overlap allowances keep everything still.
  - **leaving** folds the pose, as one history step that undo reverses to the reached pose;
  - a clip advances by the simulated time, so below 20 fps targets and physics slow together (the clip's own cap is 0.25 s,
    `fv_host_scene.cpp:354`).
- **`driven(figure)`**: the figure's clip is playing, or its ragdoll moves faster than its rest speed.
  - It replaces the scene-wide `play` for dForce Settle (`fv_host_figure.cpp:364`).
  - **For contact,** figure B counts as driven when B is, or when any figure or animated prop overlapping B's grown bounds is.
    Then a dent from another figure's moving hand hides while the hand moves.
  - A ragdoll that is only calming doesn't count, so a gizmo drag in Physics doesn't hide the dent for seconds.
  - Flesh doesn't count, since it decays to the skinned shape the still passes already read.
  - The app's `playing()` also reads `physics/*.awake` (flesh included), so the refine waits.
- **Live cloth** runs only in Physics mode, or on a clip when it's turned on (Decision 8). Settle behaves as today.
- **Sleep, one rule.**
  - **Awake while an input changed this frame:**
    - a target, the kinematic pose, a pull or pin;
    - gravity by more than 1 cm/s² (`dforce.cpp:31`);
    - the placement;
    - a collider in the island's grown bounds;
    - a setting.
  - **Awake while it is still moving:** its largest speed over the frame's simulated time is above the rest speed, 0.3 cm/s or
    0.3°/s *est.* (0.01 cm or 0.01° per 1/30 s). It doesn't depend on fps.
  - **Calming:** after `free` seconds without an input, damping ramps in over `calming` seconds. After `hold` seconds it sleeps
    anyway.
  - **The constants:**
    - cloth and flesh: 1 / 1 / 3 s at 6/s (`dforce.cpp:22-23`);
    - the ragdoll: 2 / 1 / 5 s, a guess. A ragdoll that comes to rest sleeps as soon as it is below the rest speed.
  - An island that wakes, wakes the islands it touches.
  - **On the GPU** the largest move arrives 2-3 frames late, through the readback ring. Waking is decided at once on the CPU, from
    the inputs.
  - **Settle done** = no island of the job is awake.
  - **Awake meshes stay out of the memory settle.** A displacement change wakes a settled mesh through `wakeWhatChanged`, and
    awake physics meshes join `setLiveMeshes`.

### The GPU path (step 13)
- **Generic compute.**
  - `rs::GpuBackend` gains `createProgram(spirv)` and `dispatchCompute(program, entry, groups, push)`.
  - It also gains a readback buffer usage with a mapped read.
  - Buffers come from `createBuffer`, so the residency names and prices them.
  - `FakeGpuBackend` (`tests/common/fake_gpu_backend.hpp`) records the dispatch order.
- **The cluster solve,** replacing a port of `dforce_cloth.comp.slang` as it is:
  - At build, each particle model is split deterministically into clusters of 256-1024 particles.
  - One workgroup per cluster runs every colour and every sweep of a substep in shared memory, with group barriers. Position and
    inverse mass take 16 B per particle, so 1024 particles use 16 KB.
  - **Constraints that cross clusters** (most reach links among them) run in every stretch sweep, as today's length group does (5
    a substep), plus the full sweep, in a few coloured global dispatches. Halos (overlapping clusters) are the fallback if
    boundary edges still show.
  - Islands of one kind share a dispatch per phase. Dependent kinds (body flesh and moving contact, then garment gathers, then
    cloth) run in separate dispatches.
  - The hypothesis is 15-25 dispatches a substep instead of 100-150 *est.* 13a measures barrier phases and occupancy, not only
    dispatches: about 34 colours × 6 sweeps of group barriers run in about 11 workgroups on an 11k dress. Running bend edges as
    Jacobi with averaging, to cut colours, is the first lever.
  - Solves use no float atomics.
- **A persistent posed cage per mesh a GPU island reads** (302 KB for the body). The chain scratch is shared and rewritten chain
  by chain, and cloth needs the body's posed cage and its own at once.
- **The order inside `syncDeforms`:**
  1. the participants' cages are skinned into their persistent cages;
  2. the deforming grids are built;
  3. islands run in dependency order × substeps;
  4. the displacement is written;
  5. `refineChains` reads posed cage + displacement.
- **The readback ring.** A small GPU-to-CPU ring per frame slot is read when the slot retires (`GpuBackend::retire`).
  - Each frame it brings back each island's largest move, a not-a-number flag and an over-range flag. All three are reduced with
    uint `atomicMax`, so the result doesn't depend on order.
  - Positions come back once, at a settle's end or at a bake.
  - A kernel writes 0 displacement for a position that is not a number, and clamps a displacement past its kind's limit (the
    Attach maximum for flesh). A bad step, finite or not, can't show during those 2-3 frames.
- **No `submitAndWait`.**
- **A settle in the frame.**
  - Simulated frames are recorded into the frame's command buffer within a per-frame GPU budget: 8 ms *est.* while the view or a
    figure moves, up to 25 ms *est.* while all else is still (the usual case for a settle).
  - The first frames are sized from a CPU cost model (substeps × dispatches × the per-dispatch time 13a measures). Timestamps, 2-3
    frames late, only correct the later frames.
  - So a jump, about 530 ms in one GPU frame today (`improvements.md:653`), spreads over frames, and the drape is still ready in
    about 1.5 s.
- **Asleep: 0 dispatches.**

### Protocol and UI homes
Each step that changes the wire bumps `kProtocolVersion` (`src/fv_protocol.cpp:49`) and `PROTOCOL` (`src/lib/native/props.ts:7`).
The numbers below are planned in step order; a step that ships out of order takes the next free number.

| Feature | Step, protocol | Command (through `edit`, journaled) | Topic | Scene file | UI |
|---|---|---|---|---|---|
| Contact | 1, 20 | `figure.contact {prop, on?, softness?, bulge?, reach?, gesture?}` | `contact/<prop>` {enabled, busy, patches, softness, bulge, reach} | `contact{on, softness, bulge, reach}` | Shape tab (`src/components/MorphPanel.svelte`), Contact section; Softness slider from step 3 |
| Physics | 2, 21 | `physics.mode {prop, mode}`; `physics.set {prop, strength?, gravity?, hipHeld?, letFall?, gesture?}`; host-only `physics.restore` | `physics/<prop>` {mode, awake, strength, gravity} | `physics{mode, strength, gravity, physical}` | Pose tab (`src/components/PosePanel.svelte`), Physics section |
| Pull | 2, 21 | `view.set {pick:"pull"}` (`src/fv_view.cpp:240`); `physics.pull` (one step at release) | in `physics/` | — | viewport tool |
| Strength per part | 4, 22 | `physics.set {parts}` | `parts` | `physics.parts` | Pose tab |
| Secondary bones | 5, 23 | `physics.secondary {prop, on?, bounce?, damping?, gesture?}` | `secondary` | `physics.secondary` | Shape tab, Soft body section |
| Pins | 6, 24 | `physics.pin {prop, bone, on, position?, rotation?}` | `pins` | `physics.pins` | viewport tool, Pose tab |
| Flesh | 8, 25 | `physics.soft {prop, on, lobes?, bounce?, damping?, gesture?}` | `soft` | `physics.soft` | Shape tab, Soft body section |
| Self-contact | 10, 29 | `figure.contact {self?}` | `contact/` `self` | `contact.self` | Contact section |
| Live cloth | 13c, 27 | `dforce.live {prop, onClip}` | `dforce/<prop>` `live` | `dforceLive`; `dforceMode` "live" kept again | Wardrobe tab |
| VaM | 16, 28 | `load {as: "vam", path, person?, clip?, scene?}` | `animation` (the clip's `vam`) | not yet | Anim tab |
| Cloth | — | `dforce.*`, `wardrobe.cloth`, unchanged | `dforce/<prop>` | as today | Wardrobe tab |

- **Every new command and topic follows `wardrobe.collision`:**
  - the journal's four places (`src/fv_host_journal.cpp:232, 392-393, 492, 613`);
  - the topic dropped when a prop goes (`src/fv_host_props.cpp:205`);
  - the `propTopic` union (`native.svelte.ts:247`);
  - `CARRY` for slider gestures (`src/lib/native/gesture.ts:8`);
  - `src/lib/scene/sceneFile.ts` validation.
- **A missing block reads as off.** The scene file has no protocol number (`sceneFile.ts:19, 89-100`), so "saved before protocol
  20" can't be read from it.
  - From protocol 20, the native writer always writes the `contact` block for a figure, recovery files included.
  - A figure restored with no `contact` block has contact off, so old scenes open as saved. A figure added by `load` has it on.
  - No `physics` block means Skeletal. No `soft` block means flesh off.
- **`features.dforceGpu` keeps its name** on the session topic (`props.ts:6`), and `physicsGpu` is added beside it at retirement.
  The app and `dforce-compare.py` keep reading the old name.

## Steps

Each step ships alone, with a commit and renderer pin, unit tests, and something to look at. Each heading gives the step's
difficulty, by what can go wrong rather than by time:
- **Easy:** follows a pattern the code already has.
- **Moderate:** new code with a clear shape.
- **Hard:** new numerics, or it changes a path every frame or every pose goes through.
- **Hardest:** GPU work inside the frame, or parity with drapes that are chaotic (a tiny change moves folds by centimetres).

### 1. Body contact against props, still poses. Hard. Protocol 20.

*Built 2026-11-04, awaiting the user's look. As built, it differs from the text below in these ways:*
- *The shared `.h.slang` projections and the PUBLIC `NVSHADERS_DIR` wait for step 8, the first GPU kernel. Moving the closest-point
  search into float Slang now would change bindings and the bind cache for no GPU consumer yet.*
- *Skin goes back into the body along its own normal (Softie's ray), the closest point only where that ray meets nothing within the
  depth. Near a prop's edge the closest point is its side, which pushed skin out sideways instead of back.*
- *Contact is built for a person: a figure from the library's `People/`, or one whose bones name a Genesis. The test figure has
  no Genesis bones.*
- *The Contact section sits at the top of the Shape tab, folded with its switch in the heading: the foot of a list of a few
  thousand dials isn't reachable.*
- *Not measured: the collider's `prepare` and `apply` split. Contact's own app-thread steps log over 2 ms (`contact: prepare`,
  `contact: write`); the inverse skin runs on the pool.*
- *DAZ props came forward from step 3 the same day: the user's first test scene sat a figure on a DAZ chair, which met nothing.
  Any figure prop without dents of its own (not a person) gives its shown meshes' posed cages (`posedCages`), made again once
  its own pose or shape changes (`Loaded::contactRev`) and indexed on the pool. Its cage, not its subdivided surface: a
  low-polygon cushion's limit surface sits a little inside it. `FvHost.aDazPropDentsAsItIsPosed`.*


**Measure first.** Time the collider's `prepare` and `apply` separately (`fv::timing::Accum`), to learn where its 18 ms goes
before choosing what moves to the pool.

**Lays down the core's first pieces:**
- **`collide/surface_index.*`:** `SurfaceIndex`, moved out of `bind.cpp`, made public, owning its arrays, with its filter per
  query. `bindToSurface` and `bindStrands` call it unchanged.
  - Its two files join `FV_BIND_SOURCE_SHA` and `CMAKE_CONFIGURE_DEPENDS` (`figure/CMakeLists.txt:13-18`), so a later change to it
    is a new key.
  - The move itself changes the key once, so each garment rebinds on its first wear after the update. The handover says so.
- The `TriangleSet` build (closed islands, bounds, shared pointers), `ColliderRef`, `inside(set, pLocal, depthCap)`, and
  `CageGraph`.
- Particles, the Contact and DisplacementVolume tables, and the static schedule.
- `kernels/project.h.slang` with `closestOnTriangle` and `volumePartial`, compiled as C++. `NVSHADERS_DIR` becomes PUBLIC on
  `fv_figure`.
- `StillPass` (with `after`) and `ChannelWriter` (with the no-op comparison).

**Consumer:** `physics::Contact` (`figure/physics/contact/`).
- **Lifecycle:** `StillPass`, plus `colliders` and `driven` callbacks and `patches()`.
- **The pass, in the design's order, on the core's types:**
  1. inside test;
  2. contacts projected onto the collider (share 1 against a prop);
  3. patches by edge connectivity;
  4. a DisplacementVolume per patch: geodesic falloff to R = max(reach, 3·d_max), target βV;
  5. `smoothCorrection` as a stage;
  6. the volume projected once more, since smoothing doesn't keep it;
  7. the contacts again; stages 5-7 run twice.
- **Output:** `contact:<body>`, label "Contact", through `ChannelWriter`. A pass whose result matches the channel writes nothing.

**Host** (new `src/fv_host_physics.cpp`, added to `tests/CMakeLists.txt:196-206`):
- `Loaded::contact`, beside `dforce` and `collider` (`src/fv_host_impl.hpp:174-183`), built at `fv_host_figure.cpp:360-415` for a
  Genesis figure only.
- **The feed:**
  - glTF props' triangles are read once per `Prop::model` and cached by model;
  - `toBody` as in Space;
  - hidden props (`shown`, `fv_host_props.cpp:106`), lights and cameras are skipped.
- **The snapshot** copies pointers and matrices. The body's cage without its own channel is `morphedCageView(body)` minus the own
  target (a sparse subtraction), not `morphedCage(body, own)`, which would sum the whole cage on the app thread
  (`morph_set.cpp:277-297`). The inverse skin runs in the pool job.
- **Pokes:**
  - the feed's per-frame diff of prop worlds, bounds and shown state pokes each figure whose grown bounds overlap the prop's,
    before or after. That covers the gizmo, the Transform panel's `prop.set` (`fv_host_props.cpp:1072-1111`), undo and redo,
    reparenting, riding and animated props, and restores;
  - a prop added or removed pokes too.
- **Order:** the contact pump goes first in the block at `fv_host.cpp:699`. When it writes, the host pokes the figure's collider
  and dForce, and both wait while contact is scheduled or busy. So the dress follows the dent one collider pass later, and a
  settle doesn't start on the undented body.
- **While a clip plays:** weight 0 (from step 2: while driven, as defined above).
- **Plumbing:** protocol, journal, scene file (a missing block is off) and app, as in the table. The Softness field is on the
  wire, and its slider ships in step 3, since a prop takes no share.

**Tests**
- `Contact.aBodyPressedOnABoxEndsOnItsSurface`
- `.theBulgeHoldsThePushedInVolume` after the whole pass (within 5%), on a new welded sphere (`test_dforce`'s isn't welded)
- `.noBulgeIsNoVolume`
- `.aBulgeDoesNotCrossAGap`
- `.anOpenPropCountsOnlyBehindItsFaces`
- `.aThinClosedPropUsesParity`
- `.turningItOffClearsTheChannel`
- `.playbackHoldsTheChannelAtZero`
- `.aPassThatChangesNothingWritesNothing` (no `MeshChange`)
- `Physics.oneVolumeProjectionPutsBackBetaV` (Σ A h = βV within 1e-4)
- `Physics.surfaceIndexMatchesBruteForce`
- `Physics.aScaledPropsOwnSpaceQueryMatchesATransformedCopy`
- `Physics.aStillPassDropsAStaleGeneration`
- `Physics.aStillPassWaitsForItsUpstream`
- `Physics.theChannelWriterSkipsAResultThatMatchesTheChannel` (a second identical write gives no `MeshChange`)
- `Physics.toBodyOfAScaledPlacedFigureIsInItsCentimetres`
- `FvHost.aPropMovedIntoAFigurePokesItsContact` (and one moved far away doesn't); the same through `prop.set` and through
  `history.undo`
- `FvHost.aContactWritePokesTheColliderAndDforceOnce` (and their writes poke nothing back)
- `FvHost.aRiggedDazPropGetsNoContactPass`
- `FvHost.contactSettingsSurviveTheSceneFileAndUndo`
- `FvHost.anOldSceneOpensWithContactOff`
- `FvHost.exportCarriesTheContactChannel`
- vitest for the scene file's contact block, a missing one included
- `test_wardrobe` (44 tests) and `BindCache.*` (6) stay green, as the `SurfaceIndex` regression

**Look at:**
- A figure seated on a box prop: the buttocks and thighs should flatten on the seat and spread at its edge.
- Bulge 0 gives a dimple only.
- Off looks as before.
- A dress over it follows the dent one collider pass later.
- A box moved from the Transform panel, then undone, dents and un-dents.

**Changes from the contact design, each with its reason:**
1. **Home.** The pass lives in `figure/physics/contact/`, not `figure/contact/`, and `SurfaceIndex` becomes public. The ragdoll,
   flesh and cloth use them too.
2. **Lifecycle and bulge.** The lifecycle is `StillPass`, not a third copy, and the bulge is the shared volume constraint. Its
   result is the design's formula exactly, and it is projected again after smoothing.
3. **Two figures move to step 3,** for a smaller first ship. Their design is unchanged.
4. **"While a clip plays" becomes "while driven"** from step 2, since physics also moves the pose.
5. **What leaves the app thread** is chosen after measuring `prepare` and `apply`. The snapshot is pointers and matrices, and the
   inverse skin goes to the pool, against the design's 5 ms target.
6. **Two of the design's interaction claims are built here, not inherited.** Today a finished pass doesn't poke the collider
   (`fv_host.cpp:685-721`), and a pass whose correction is unchanged still writes (`collider.cpp:373-383`). The host pokes, and
   `ChannelWriter` compares.
7. **Old scenes:** "off for scenes saved before protocol 20" becomes "a missing block is off", since the scene file has no
   protocol number.
8. **Softness ships in step 3,** where it first does something.

Everything else stands as the user decided it:
- the still-pose slice;
- the volume-keeping bulge, the geodesic reach and smoothing;
- the softness shares;
- the hidden channel;
- protocol 20 and the Shape tab.

### 2. Ragdoll: the Physics mode, the pull, rest. Hardest. Protocol 21. Depends on 1.

*Built 2026-11-04 (renderer 51f2dad, 1f24594, 99f58de, d312d44); the user's first look the same day: "so good". As built, it differs from the text
below in these ways:*
- *One rigid world per figure (`figure/physics/rigid/world.*`), not islands: no merging, no kinematic timeline, and no per-kind
  predict. Islands come with two ragdolls (step 6).*
- *Bodies are capsules only, fitted by principal axes to the cage vertices whose strongest bone is in the part (2-98% of their
  extent, median radius). A part with too few of them gets a capsule along its bone, or across its child joints (the hip).
  Each body has a mass floor of 1.5% of the figure and an inertia floor of a solid ball 3 cm across. No compounds. Twist
  bones are parts only where a part hangs below them (G8); on G9 they go with their limb.*
- *The solve: the joint anchors, the drives and the hip's pin are solved exactly over the body's tree (Baraff 1996, a sparse
  factorisation leaves first); loops, the pull's force-limited pin and the Euler limits are swept after. Gauss-Seidel alone left
  0.077° of sag after 4 sweeps.*
- *The limits are inequalities along the rows of the inverse Euler-rate map, damped near the gimbal. Each axis is recomputed after
  the one before it moved, which a stale angle got wrong.*
- *Gravity feed-forward goes through each drive's spring (and the hip's pin) as an offset of its rest, not as an external torque:
  the torque's linearisation left 0.009°. The drives are damped in the solve (Macklin 2016's damped XPBD), critically for the
  load they carry.*
- *Hold 0 is limp: no drive and no feed-forward, so the figure hangs from the hip. Above 0 the pose holds exactly, and Hold only
  sets how far a push bends it.*
- *The hip is held hard, not by a soft pin: a soft hip let the whole body sway on it, and only the hip's own damping, a few
  kilograms of the body's fifty, reached that sway. A pull bends the spine and the limbs instead. Let it fall frees it.*
- *The Pull is a CPU ray against the capsules, not `pickAt`: there's no 1-2 frame wait, and clothing and hair don't get in its way. The pin's
  force limit is 3 × the figure's weight. The release sets the bodies down at rest (at Hold 0.05 the swing carried on about 50°
  otherwise), sets the channels to the pose reached, and records "Pull <figure>" (ops `pose.set` then `physics.restore`), not a
  `physics.pull` command.*
- *In the app, the Pull is a "Drag pulls" switch in the Physics section, on by default. In Physics mode a drag on the body pulls
  it, and a drag off it orbits. Off, a click picks a bone for the rotate rings as before.*
- *The gizmo has no path of its own in Physics mode: it sets the channels from the shown pose plus its drag, as in Skeletal mode.
  At rest the shown pose is the target, so the two agree.*
- *Not built: `FigureDriver::Hold`, `driven()` (dForce and contact see a moving ragdoll as they see a dragged slider, and run
  once it sleeps), the gizmo's delta path, and the step's "measure first" (a clip's write-back on a dressed G9).*
- *Tests: an inline skeleton named and shaped as Genesis 9 (`tests/figure/test_ragdoll.cpp`), not a real figure. Built:
  `Ragdoll.aGenesisSkeletonGivesItsParts`, `enteringPhysicsMovesNoBone`, `aLowHoldStillHoldsThePoseAndZeroIsLimp`,
  `aPulledHandReachesItsTargetAndTheElbowKeepsItsLimits`, `aReleasedPullDoesNotDrift`, `aKneeNeverBendsPastItsLimit`,
  `letFallItLiesOnTheGroundAndSleeps`, `itSleepsOnceStillAndThenWritesNothing` (a target change rests in about 4 s),
  `leavingKeepsThePoseInTheChannels`, `thePhysicalLayerRoundTrips`; `Physics.aFrameTakesWholeSubstepsAndCarriesTheRest`,
  `sameInputsSameSteps`, `aFallKeepsRealTime`, `aDriveWithGravityFedForwardHoldsAnArmLevel`, `aLimitStopsAFallingArm`,
  `aCapsuleRestsOnTheGroundAndSleeps`, `aCapsuleRestsOnABoxProp`, `capsulesPartAndAnOverlapTheyCameInWithIsKept`,
  `eulerNearTakesTheBranchNearest`; `FvHost.physicsModeIsAStepAndTheSceneFileKeepsIt`, `aPullTurnsTheHeadAndIsOneStep`,
  `leavingPhysicsKeepsTheReachedPose`. The rest of the list below is not written.*

**Measure first:** a DAZ clip on a dressed G9, reading `[fv-time]` for `pose.setMany`, `driver.run`, `morph.flush` and
`applyMesh`.
- This sets the Physics-mode write-back budget and fills the gap at `improvements.md:580`.
- JCMs are summed into the cage on the CPU, and a refined mesh reports its whole cage, so a posed frame costs about the dial path,
  not a bone drag's 0.18 ms.

**Lays down the rest of the core:**
- `physics::World`: rigid bodies, Joints (inequality limits with true gradients), Pins, Contacts with rolling resistance, islands
  (merged when they touch), the fixed-h clock with carry, the kinematic timeline, per-kind predict, and sleep on velocity
  thresholds.
- `kernels/` gains `jointAngular`, `eulerRateInverse` and `integrate`.
- `Capsule`, compound and `Plane` shapes; capsule–capsule, capsule–`TriangleSet` (segment to triangle, through the index) and
  capsule–plane contacts with friction; the pair filter with overlap allowances.

**PoseRig and the driver:** `segmentOf`, `channelsFor`, the physical layer, `restVersion`, `foldPhysical`, and
`FigureDriver::Hold`.

**`physics::Ragdoll`** (`figure/physics/rig/`):
- **Bodies.** About 20 on G9 and 26 on G8, by `wardrobe::parseBone` slots (`figure/wardrobe/fit/bones.hpp:39`): hip with pelvis,
  abdomen, chest, neck, head, collars, upper arms, forearms, hands, thighs, shins and feet. G8's bend and twist bones are two
  bodies with a hinge.
- **Shapes:**
  - limbs: a capsule along `segmentOf`, with the median radius of the cage vertices whose strongest bone it is (as `meshLimbs`
    works, `fit/regions.hpp:42`), G9's twist bones counted with their limb;
  - torso bodies with several children (hip with pelvis, chest): a principal-axis capsule or a two-capsule compound fitted to
    their vertices;
  - all on the morphed shape, rebuilt when `restVersion` changes.
- **Frames:** each body's frame is its principal frame, with joint frames stored relative to it.
- **Mass:** 1 g/cm³.
- **Joints:** the box rule above, with the anatomical fallback table for unclamped axes.
- **Drives:** load-normalised compliance and gravity feed-forward.
- **The hip** is a free body, held by a soft pin where it entered unless "Let it fall" is on. The figure root stays the placement.

**`physics::FigurePhysics`:** `setMode`, `setStrength`, `setGravity`, `grab`, `drag`, `release`, `step` and `awake`.

**Host:**
- `Loaded::physics` for a Genesis figure, and `stepPhysics()` in the frame, with the holds opened before the queued work.
- **Colliders:**
  - the ground plane at the renderer's ground height (`src/fv_host_lighting.cpp:79`; auto ground `fv_host_props.cpp:886-888`);
  - step 1's props.
- **`driven()`** replaces the scene-wide `playing` for dForce, and contact gets its own rule (above).
- **The gizmo in Physics** applies its delta to the target.
- **Pull:**
  - the press calls `pickAt`, whose hit comes 1-2 frames later (`src/renderer.hpp:697-715`); `grab` then takes the body nearest
    the hit;
  - a move drags a compliant pin, with a force limit, along the camera ray at the press depth;
  - on release the targets take the reached pose, as one `physics.pull` history step. With gravity compensation it rests there.
- **History:** `physics.restore`, and leaving as one entry.

**App:**
- A Physics section in the Pose tab: a mode switch, a Hold slider (strength), Gravity, Let it fall, and the Pull tool.
- `playing()` includes `physics/*.awake`.

**Tests** (an inline chain rig, as `tests/figure/test_pose_gizmo.cpp` builds one, shared in `tests/figure/physics_rigs.hpp`)
- `Ragdoll.enteringPhysicsMovesNoBone`, in an A-pose and seated, over 3 s at the defaults (under 1e-3°)
- `.anAPoseArmHoldsAtTheDefaultHoldUnderGravity` (Hold 0.8, 5 s, under 0.01°, then sleeps)
- `.holdIsTheSameSagAtAShoulderAndAWrist` (a push gives the same angle within 10%)
- `.fallsOntoTheGroundAtZero` (lowest point at the ground, within the gap)
- `.aKneeNeverBendsPastItsLimit` under a hard pull (within 0.5°)
- `.aLimbPressedIntoALimitSleeps` within its hold time
- `.aShoulderSweptThroughNinetyGivesSteadyChannels` (monotonic, no JCM jump)
- `.aFormulaDrivenChannelKeepsItsBox` (folding cuts nothing where driven ≠ 0)
- `.aLockedAxisFollowsItsFormula` (box [driven, driven])
- `.aPulledHandReachesItsTarget` (within 0.5 cm, the elbow within its limits)
- `.aReleasedPullDoesNotDrift` (under 0.01° over 3 s)
- `.aBendTwistPairRoundTripsItsChannels` (random in-box triples, within 1e-3°)
- `.twoThighsPushedTogetherStopAtContact`
- `.aCapsuleEndsAtItsChildJointUnderACentreOffset`
- `.capsulesRebuildOnARestMoveAndTheSkinsStillRebind`
- `.setPhysicalLeavesPosedAtTheTarget`
- `.aFallKeepsRealTime` (a 1 m drop lands in 0.45 s within 2%)
- `.itSleepsOnceStillAndThenWritesNothing`
- `.aSlumpOnAPlaneSleepsBeforeTheForcedSleep`
- `.aCapsuleRestsOnABoxProp`
- `.leavingFoldsThePhysicalPose`
- `Physics.aFrameTakesWholeSubstepsAndCarriesTheRest`
- `Physics.sameInputsSameSteps` (bit for bit)
- `FvHost.oneDriverRunPerFigurePerFrame` (a queued `pose.set`, a gizmo edit, a clip with dials, and physics in one frame; counts
  `driver.run`)
- `FvHost.aGizmoDragInPhysicsMovesTheTargetByTheDragOnly`
- `FvHost.undoingLeavePhysicsShowsTheReachedPose` (within 1e-3°)
- `FvHost.anAsleepFigureMakesNoSetManyNoSetLocalAndNoSceneChanges` (the sync returns early, `scene_residency.cpp:3044`)
- `FvHost.physicsModeTopicSceneFileAndUndo` (`HostRig` over `FakeHostRenderer`, `tests/test_fv_host.cpp:58`)

**Look at:**
- Switch a G9 figure to Physics, in an A-pose and seated: nothing moves.
- Pull a hand: the arm follows, then the torso, and the elbow never bends back.
- Let go: it stays, and the still refines a second or two after it stops (5 s at most).
- Hold 0 with Let it fall: it slumps onto the ground or a box prop at real speed, and comes to rest.
- Back to Skeletal: the pose stays. Undo: Physics again, in the same pose.

### 3. Contact between figures, and DAZ props as colliders. Moderate. Depends on 1. No wire change.

*Built 2026-11-04, awaiting the user's look. As built, it differs from the text below in these ways:*
- *Another person is met by their body mesh alone, posed without their own dent (`posedCages`'s `without`), and made again only
  when their pose or shape changes. Their own dent changes nothing they are met by, so the two passes don't chase each other.*
- *The share is `overlapShare`: this body's softness over the two, half each when both are 0, all of it when the other's
  contact is off. The pass now holds a share through its rounds after smoothing (`keep`, how deep a vertex may stay, set where
  it starts). Step 1's code took the share of what was left each round, so a body crept toward giving the whole overlap.*
- *Pokes see a person by their bones grown by 25 cm (`boneBounds`), not their posed cage, so a drag doesn't pose a cage every
  frame. A figure's own changes don't poke it through `pokeContacts`. Changing Softness or the switch pokes the people it touches,
  whose share it changes.*
- *"Driven" is another figure's awake ragdoll, besides a clip (scene-wide, as before). Another figure dragged by a slider or the
  gizmo isn't: its dent waits for the pause, as a prop's does. The contact topic gains `held` (an added field, no protocol
  change), and the Shape tab's section says "paused" while it's held.*
- *The ragdoll doesn't meet other bodies yet (`contactColliders(f, false)`): that's step 6's two ragdolls.*
- *Tests: `Contact.twoBodiesSplitTheOverlapBySoftness`; `FvHost.twoPeoplePressedTogetherDentEachOtherAndRest` (both dent, then
  100 frames with neither busy, which covers `aSecondPassWritesNothing` and `aWriteOnOneFigureDoesNotPokeTheOther`; softness 1
  against 0 leaves the firm one undented), `anotherFiguresPoseChangePokesContact`,
  `aDentFromAnotherFiguresRagdollIsHeldWhileItMoves`. The host tests' bodies are two 12-vertex Box Figures turned 45 degrees, corner
  into corner.*
- *Not measured: a pass against another Genesis 9 body (their cage posed on the app thread as the pass starts, and indexed on the
  pool once per pose of theirs).*
- **Shares:** softness splits the overlap. Each pass reads the other body through `morphedCageView` minus that body's own
  `contact:` target, and `skinLocal`.
- **Pokes:** each figure's edit changes poke the contact of figures whose grown bounds overlap it, after the per-figure loop. A
  contact write on A never pokes B, since drained writes never enter that list.
- **Hidden while another moves:** B's channel is at weight 0 while any figure or animated prop overlapping B is driven.
- **DAZ props:** built with step 1 (see its notes): every figure prop that isn't a person, rigged or not, gives its posed cages.
  What's left for them here is the hiding while one is driven, above.
- **UI:** the Softness slider in the Contact section.
- **Tests:**
  - `Contact.twoBodiesSplitTheOverlapBySoftness`
  - `.aSecondPassWritesNothing`
  - `.aWriteOnOneFigureDoesNotPokeTheOther`
  - `.aDentFromAnotherFiguresMovingHandIsHiddenWhileItMoves`
  - `FvHost.anotherFiguresPoseChangePokesContact`
- **Look at:** a hand on another figure's thigh gives a shallow dent and no gap.

### 4. Animation through physics: strength overall and per part. Easy. Protocol 22. Depends on 2.

*Built 2026-11-04, awaiting the user's look. As built, it differs from the text below in these ways:*
- *Protocol 23: 22 went to water on the ground, built the same day in another session. The later steps' numbers move up by one.*
- *A Hold per body group: `PhysicsSettings::parts`, by `pose::groupOf`, with a group not listed following the figure's Hold. A
  group at 0 gets no gravity feed-forward either. The physics topic lists the figure's own `groups` and the `parts` that have a
  Hold of their own, and the Pose tab's Physics section has a slider per group, with a mark that gives a group back the
  figure's Hold.*
- *`groupOf` put Genesis 9's `l_shoulder` and `l_upperarm` under "Other", in the Pose tab too. They're the arm's now.*
- *Full Hold needed no kinematic path: a hard drive solved exactly over the tree reaches its target within a frame's first
  substep (`atFullStrengthAClipPlaysAsInSkeletal` passes with the sweep and without). The sweep (`RigidWorld::onSubstep`) is
  for the motion within a frame. Without it, a 15 fps clip moved the body in a jump and then held it still, so at a frame's end
  the hip didn't turn; with it, the hip turns at the clip's rate (`aClipMovesTheBodyThroughTheFrame`, within 25%, which fails
  without the sweep).*
- *It sweeps only while a clip plays (`setClip`). A pull's release and a slider still jump: sweeping from the old target would
  tug a released arm back toward where it was.*
- *While a clip plays, the ragdoll is woken every frame, so it stays awake through a held moment.*
- *In Physics mode the clip advances by at most the ragdoll's longest frame (1/20 s), so a slow frame slows both. Otherwise the
  sweep ran the body a third too fast at 15 fps.*
- *Tests: `Ragdoll.atFullStrengthAClipPlaysAsInSkeletal` (60 and 15 fps, under 0.01 degrees),
  `aClipMovesTheBodyThroughTheFrame`, `looseArmsSwingWhileTheTorsoFollows` (torso under 0.05 degrees off, a loose arm over 3),
  `aClipKeepsItAwakeAndItSleepsOnceTheClipStops`, the groups in `aGenesisSkeletonGivesItsParts`;
  `FvHost.aGroupsHoldIsAStepAndTheSceneFileKeepsIt`, `aClipPlaysThroughPhysicsMode`; vitest `sceneFile`.*
- *Not tried: a DAZ walk on a Genesis 9. At full Hold the ground's contact may lift a foot the clip puts into the floor.*
- **What exists:** `applyFigureAnimation` already writes `Axis::value`, which is now the target.
- **This step adds:**
  - strength per part group (`groupOf`), as `physics.set {parts}`;
  - strength 1 as a hard drive, posed kinematically and swept within the frame while nothing else acts on it, so a stiff part has
    no lag;
  - a clip keeps the island awake;
  - in Physics, the clip advances by the simulated time.
- **Tests:** `atFullStrengthAClipPlaysAsInSkeletal` (within 0.01°, at 60 fps and at 15 fps), `looseArmsSwingWhileTheTorsoFollows`,
  `sleepsAfterTheClipStops`.
- **Look at:** a DAZ walk in Physics, with loose arms.

### 5. Secondary motion with bones (pectorals), in both modes. Easy. Protocol 23. Depends on 2.

*Built 2026-11-04, awaiting the user's look. As built, it differs from the text below in these ways:*
- *Protocol 24 (see step 4).*
- *The library check: Genesis 9's `l_pectoral` and `r_pectoral` hang from `spine3`, not the chest bone `spine4`; Genesis 8's
  `lPectoral` and `rPectoral` from `chest`. Both have rotation boxes of 10, 10 and 15 degrees (ZYX) and translations of 3 cm.
  Only rotation is simulated; the translations keep their channels.*
- *`physics::Secondary` (`figure/physics/rig/secondary.*`) is a small world of its own on the rigid core. Each soft bone is a
  ball on its bone's middle, jointed to the bone it hangs from, which is the world here: the joint's anchor and frame follow that
  bone, swept across the frame's substeps, so its motion reaches the ball as acceleration. The spring is set by frequency (Bounce:
  8 Hz firm to 1.5 Hz loose) and damping ratio (Damping), so the ball's mass doesn't matter. Gravity is fed forward.*
- *The rig's physical layer now takes the bones a writer owns (`setPhysical` and `foldPhysical`'s `owned`). Before, each write
  replaced the whole layer, so the ragdoll and the chest would have wiped each other's bones, and leaving Physics would have
  folded the bounce into the soft bones' channels.*
- *A move of the bone they hang from past 30 cm or 45 degrees in one frame (a preset, an undo, a scene opening) is a jump: they go
  with it at rest instead of being flung. Once still they show their channels exactly again.*
- *Off by default, as jiggle will be. A figure without soft bones keeps the settings (the topic says `available: false`).*
- *Tests: `Secondary.overshootsThenSettles`, `aStillFigureWritesNothing`, `theRagdollAndTheChestKeepTheirOwnBones`;
  `FvHost.softBodySettingsAreAStepAndTheSceneFileKeepsThem`; vitest `sceneFile`, `scene`, `gesture`. On the test skeleton, given
  Genesis 9-style pectorals.*
- *Not tried on a real figure: how a walk's bounce looks at the default Bounce 0.5 (4.75 Hz) and Damping 0.3.*
- **How:** two drive-sprung bodies on the chest, which react to the chest's acceleration through the physical layer.
- **UI:** Shape tab, Soft body section (Bounce, Damping), through `physics.secondary`.
- **Check first:** the pectoral bone names and channels in the user's library.
- **Tests:** `overshootsThenSettles`, `aStillFigureWritesNothing`.

### 6. Pins and two ragdolls. Moderate. Protocol 24. Depends on 2.

*Built 2026-11-04, awaiting the user's look. As built, it differs from the text below in these ways:*
- *Protocol 26: 25 went to a body of water, built the same day in another session.*
- *A pin holds the part a bone is in (a finger pins its hand) where it is now, at its middle (a shin at the knee), and its turn
  too unless asked not to. It's stiff: 0.1 mm under the figure's whole weight. Its force limit defaults to 10 times that weight,
  past which it slips. Pins sit in the world between the hip's pin and the Pull's, so neither shifts the other's index. Leaving
  Physics lets every pin go; undoing that holds them again. `physics.pin {prop, bone, on?, rotation?}`; the scene state's
  `physics.pins` keeps where each is held. The Pose tab's Physics section pins the selected bone's part and lists the pins.
  "Pin where it is" from the Pull tool isn't built.*
- *Two ragdolls: no merged island. `stepTogether` snapshots every ragdoll's capsules at the frame's start, and each figure
  meets the others' as fixed capsules for that frame (`RigidWorld::others`), each pushing itself all the way out. Which one
  steps first then changes nothing, bit for bit. The cost is a frame's lag between them: each sees where the other was. A pair at
  different scales doesn't meet.*
- *Another figure's capsules have their own allowance (`othersAllowed`), granted when that figure is first met and only
  shrinking. The fixed allowances are granted again at every target change, so with them two figures with clips would sink
  into each other.*
- *A ragdoll now also meets the people who aren't in Physics mode, by their posed bodies (the step-3 sets).*
- *Tests: `Ragdoll.aPinnedHandHoldsAgainstGravity`, `aForceLimitLetsAPinSlip` (with unpinning and leaving),
  `twoRagdollsDroppedOnEachOtherEndApartWhicheverIsFirst` (they meet, end under 1 cm into each other and asleep, and end the
  same with either first); `FvHost.aPinIsAStepAndTheSceneFileKeepsIt`.*
- *Not tried on real figures: two ragdolls in a hug, or with clips.*
- **Pins:**
  - on the hip (pelvis), chest, head, hands, knees (a point on the shin at the knee) and feet; position and/or rotation;
  - α from a spring, β from a damper, |λ| ≤ F_max·h², with the units in the data model;
  - "pin where it is" from the Pull tool or the Pose tab.
- **Two ragdolls:** capsule contacts across two figures, in one merged island per frame, through the relative similarity.
- **Tests:** `aPinnedHandHoldsAgainstGravity`, `aForceLimitLetsAPinSlip`, `twoRagdollsDroppedOnEachOtherEndApartWhicheverIsFirst`
  (penetration under the gap, the same result with the order swapped).

### 7. The fixed partition: gate G0. Moderate. Depends on 1.

*Built 2026-11-04. Gate G0 passed, with a fixed count instead of one from the model. As built:*
- *The noise floor, on `fv_parity`'s four dForce cases (SITB standing and striding, the Kai Dress, the cloth case), measured
  with a temporary block-count override:*
  - *Today's solver isn't repeatable: two runs of one build at the same partition differ by up to 57 vertices inside the body,
    0.31 cm of hem and 0.64 cm of drape size (the bra and belt of the cloth case, the shirt, both strides). The skirt standing
    is the same to the bit.*
  - *The cause is upstream of the cloth: the posed body differs between runs by a rounding flip (at most 1e-5 cm, 9 of 25,182
    vertices; the posed bra 1 vertex), which a chaotic drape grows to centimetres. Morph files load concurrently and are
    applied as they land, so the order of a float sum likely changes. Not fixed here (see Open).*
  - *The partition isn't noise but a convergence choice: the SITB skirt's hem goes 4.80 cm at 4 or 8 blocks, 4.75 at 16 and
    32, 4.66 at 64, 4.63 at 41. That's today's "drapes change with the core count", about 2% of a hem.*
- *The particle core moved into `figure/physics/particles/`: `projectDistance`, `projectAttach`, `integrate`, `partitionRows`
  and `sweepBlocks`, with λ in double. dForce calls them. At today's block count the moved solver settles a test garment the
  same to the bit (checked with a temporary dump test).*
- *The block count is fixed at 32 (`kBlocks`) for every model and machine, not derived from the model as written below. 32 is
  what this 16-core machine used, so its drapes stay as they were, and every other machine now drapes as it does. A count
  from the vertex count (41 for SITB) shifted the skirt's hems by 2 standard deviations of the spread, all one way.*
- *Gate G0 at 32 blocks, against eight runs of today's solver at 4 to 64 blocks: 142 of 152 numbers (hem, stretch p99, inside,
  over-stretched) inside their range, about what a draw from the same spread does; mean shifts under half a standard deviation;
  the skirt standing the same to the bit. Settle time x1.014 over all steps, x1.032 at worst (the gate allows 1.1).*
- *`dforce-compare.py` wasn't run: the headless renderer settles on the GPU solver now, which the CPU partition doesn't touch.*
- *`Physics.theStepDoesNotDependOnTheThreadCount`: the swinging-thigh skirt, a row tethered, settled on the pool and on one
  thread (`jobs::Serial`, a new scope that runs `parallelFor` on the calling thread) the same to the bit. The 52 `Dforce.*` and
  21 `DforceStrands.*` tests pass unchanged.*
- *Then the posing was made repeatable (the same day, renderer commit below; see `docs/improvements.md`): every run of the four
  cases is now the same to the bit. The baseline for G1 is those runs (`repeatable`, `repeatable_b`), not the 32-block ones
  (`fixed32`, which still carry the posing noise). They're kept with the noise runs and the scripts that took and judged them in
  `scripts/physics-gate/` (`run.py`, `gate.py`, `shift.py`, `compare.py`). With repeatable runs, G1 can compare drapes to the
  bit where nothing should change, and against the partition's spread where something does.*
- **Measure the noise floor first:** today's solver at pool size 1 against N, on the `fv_parity` dForce cases
  (`figure/tools/cases/dforce_*.json`) and the `dforce-compare.py` bars. This is what bit-level changes alone move a chaotic drape
  by.
- **The particle core comes out of `solver.cpp`:** the integrate, the block sweep and the tether become `physics/` code over
  `projectDistance` and `projectAttach`, with λ in double on the CPU. dForce calls them from then on.
- **The partition is fixed at build,** with the block count from the model, so drapes are the same on any core count.
- **Gate G0.**
- **Look at:** nothing should change.

### 8. Jiggle: soft flesh on the CPU, and the GPU displacement stage. Hard. Protocol 25. Depends on 2 and 7.

*Built 2026-11-04 (renderer e42b647), awaiting the user's look. As built, it differs from the text below in these ways:*
- *Protocol 27 (25 and 26 went to the ground's water and to pins): `physics.soft {prop, on?, softness?: {chest, glutes, belly,
  thighs}, damping?, gesture?}`, the `soft/<prop>` topic (with `subdivided`), the scene file's `soft`.*
- *The displacement is the mesh record's (`MeshRecord::displacement`, `RetainedScene::setMeshDisplacement`; all zeros drops it),
  with one buffer per mesh (`MeshGpu::Refine::displacement`), not per drawer: a figure's meshes aren't instanced. It is added
  only on drawers that pose their cage. The stencil shader's new row form has neither row starts nor columns: base plus offset.
  It wakes a settled mesh and runs its skin again; the ledger counts it as working memory. A prim's bounds stay its cage's (an
  offset is at most 3 cm).*
- *The breasts are the pectoral bones' own skin weights (Genesis 8 and 9 both have them), not a landmark patch. The glutes, the
  belly and the thighs are patches around the hip joints and the belly's bone with a facing filter, split at the midline. On
  Mirel (Genesis 9) that is 327 particles a breast, 113 a glute, 111 for the belly and 113 a thigh: 1,216 in all, against the
  10-15k estimated. Genesis 8 Basic Female has 935 (`fv_parity`, `figure/tools/cases/flesh.json`).*
- *The solve is in each particle's offset from its skinned target, not its position, so the rest state is exactly 0, a lobe
  carried at a steady speed doesn't move, and a hitch is nothing at all. The skin's motion is felt as the change of its
  velocity from one frame to the next, capped at 5 g, so a pose preset sways the flesh instead of kicking it.*
- *An edge keeps its two ends' offsets together (a zero-length spring between the offsets) instead of a distance row with a rest
  length from the skinned shape: it resists shear and bend as well as stretch, the same in any pose.*
- *No screw re-skin past 10°: the targets are the frame's skin, and the skin's velocity over a frame is the chord's. Flesh at
  8 Hz and under can't tell.*
- *It runs on the app thread, not the pool's priority lane: a frame's solve is 0.23 ms on Mirel, and the lobes' skin with the
  solve at rest 0.18 ms. A forced sleep snaps at the 3 s hold rather than fading over 0.25 s; by then the calming has it near 0.*
- *Softness per part (chest, glutes, belly, thighs), from 8 Hz to 1.5 Hz as the chest's soft bones are, and one damping ratio.
  Defaults 0.7, 0.6, 0.3 and 0.4, damping 0.3: a walk's bob (2 cm at 2 Hz) swings Mirel's breasts 0.7 cm and her glutes 0.3.*
- *A dial that moves the lobes' cage (a breast's size) moves them with their skin and isn't felt, so a shape edit doesn't
  wobble.*
- *The lobes' skin is `dforce::skinLocal` over a list of vertices, held to `tests/common/skin_reference.hpp` within 0.02 mm
  (doubles against the GPU's floats), not bit for bit: the displacement is a difference, so that is all that could show.*
- *Tests: `RetainedDeform.ADisplacementAddsAfterTheCageSkin`, `AnUnchangedDisplacementRunsNoSkin`,
  `AZeroDisplacementDropsTheStage`, `ADisplacementWakesASettledMesh`; `Soft.*` (12, with `aPartAtNoSoftnessHoldsToItsSkin`,
  `aShapeDialMovesTheLobesWithoutAJiggle` and `eachBreastIsItsPectoralsWeights`; "pressing one breast" is `oneBreastMovingLeavesTheOtherStill`, since nothing presses
  until step 11); `FvHost.softFleshSettingsAreAStepAndTheSceneFileKeepsThem`. No thread-count case: it runs on one thread.*

**Renderer:**
- `RetainedScene::setMeshDisplacement`, `SceneChanges::displacements`, and `empty()` updated (`scene_retained.cpp:62-66`).
- A displacement buffer per drawer.
- The stencil add mode after the barrier at `scene_residency.cpp:627`.
- Also touched:
  - the skin condition gains a changed displacement (`:2742`);
  - `chainBytes` (`:558-567`);
  - `wakeWhatChanged`;
  - motion rows;
  - the ledger.
- `FigureFeed::syncDisplacement`.

**Flesh** (`figure/physics/flesh/`):
- **Lobes:** each breast, each glute, the belly and each thigh, from `BodyLandmarks`/`FieldPatch`
  (`figure/materials/procedural.hpp:40-62`), split at the midline. The weight sets the attachment's compliance.
- **Constraints:**
  - distance on `CageGraph` edges, with rest lengths taken from the skinned shape each frame;
  - one DisplacementVolume per lobe against the skinned surface;
  - an attachment with a 3 cm maximum and a 0.5 cm back stop.
- **Motion:**
  - no gravity: the motion comes from the skinned frame's acceleration, so the rest state is exactly the skinned shape;
  - predict damps and clamps velocity relative to the target;
  - targets are sampled on the solver's timeline, with the screw re-skin past 10° a frame.
- **Targets:** a CPU skin of the lobe subset from `morphedCageView(body)` after the holds close, through 8 influences and the
  dual-quaternion share, so the displacement shows no seam against the GPU skin.
- **Frame physics** runs on the pool's priority lane.
- **Default and UI:** off by default, with softness per lobe in the Shape tab. Until step 9, the section says conforming clothing
  doesn't follow the flesh yet.

**Tests**
- `RetainedDeform.aDisplacementAddsAfterTheCageSkin`, `.anUnchangedOneRunsNoSkin`, `.aZeroDisplacementDropsTheStage`,
  `.itWakesASettledMesh` (`FakeGpuBackend`, `tests/test_retained_deform.cpp`)
- `Soft.aStillFigureDoesNotMove`
- `.aStoppingChestOvershootsThenDecaysToTheSkinnedShape` (displacement 0 at sleep)
- `.aLobeMovingWithItsSkinAt600CmPerSecondStaysOnIt` (under 0.01 cm)
- `.aConstantVelocityTargetUnderJitteredFramesLeavesNoDisplacement` (16-35 ms frames, under 0.01 cm)
- `.aHitchMovesTheLobeWithoutAKick`
- `.volumeWithinFivePercent`
- `.pressingOneBreastDoesNotInflateTheOther`
- `.theBackStopKeepsSkinOutOfTheBody`
- `.subsetSkinMatchesTheGpuSkinReference` (`tests/common/skin_reference.hpp`, 8 influences and dual quaternions, bit for bit with
  the fake backend)
- `Physics.theStepDoesNotDependOnTheThreadCount` (bit for bit, pool of 1 against N)
- all `Dforce.*` stay green

**Measure:** the frame cost of flesh with a CPU settle and a collider pass running on the pool.

**Look at:** a walk on G9: the chest and glutes trail and settle, and the still refines.

### 9. Clothing follows the flesh. Moderate. Depends on 8.

*Built 2026-11-04, awaiting the user's look. As built, it differs from the text below in these ways:*
- *The gather is on the CPU, not a stencil pass: the body's offsets are the CPU's already, and an item's gather is 0.01-0.03 ms
  (`physics::followFlesh`, `figure/physics/flesh/follow.hpp`). Each item mesh then gets its own displacement through
  `RetainedScene::setMeshDisplacement`, as the body does. Its rigid groups move as one, as its morphs do.*
- *`WornItem::follows`: each conforming mesh's binding and rigidity (not strand hair). Items bound nowhere near the lobes are
  skipped (`physics::bindsTo`).*
- *The second site is per drawn vertex, not through a drawn-to-cage index on the GPU: the host spreads a cage's offsets over its
  drawn vertices (`physics::drawnOffsets`, `BuiltMesh::renderIndex`), and the residency adds them after the plain skin (skin into
  the chain scratch, then the add row into the drawer's positions; the normals stay the skin's). The body takes the same site, so
  the flesh shows at subdivision 0 too, and the `soft/` topic no longer has `subdivided`.*
- *The spaces: on Mirel the She Is The Boss outfit's four meshes stand where the body does (their nodes' worlds equal), as Box
  Shirt does; `showFlesh` turns the offsets by the linear part between the two worlds where they differ.*
- *Measured (`fv_parity`, `flesh.json`'s dressed step, a 2 cm bob at 2 Hz): the bra and the shirt move 0.354 and 0.355 cm where the
  body under them moves 0.355; the skirt 0.12, the belt 0.04.*
- *dForce garments follow too (their binding is the same); the drape still simulates against the body without the flesh.*
- *Tests: `Soft.aBoundTopMovesWithTheChest`, `Soft.anUnboundItemStays`, `RetainedDeform.AnUnrefinedGarmentTakesItsDisplacementAfterThePlainSkin`,
  `Wardrobe.AConformingItemKeepsItsBindingForTheFlesh`, `FigureFeed.AMeshDrawnAsItIsHasADrawnVertexForEachOfItsBuilds`.*

- **Expose the binding.** `WornItem` gets a handle on each conforming garment's `SurfaceBinding`, which the `Follower` closure
  already keeps alive (`figure_wardrobe.cpp:892-898`).
- **Each frame:** the garment's displacement is the barycentric gather of the body's (3 columns of weights), as a stencil pass in
  the same frame.
- **Unrefined meshes:** the displacement's second site, after the plain skin, through a drawn-to-cage index. Live cloth on such
  meshes in 13c uses it too.
- **Check first:** that the body's and the garment's mesh-local spaces match. If they don't, the gather carries the 3×3 between
  them.
- **Flesh** may now be on under conforming clothing.
- **Tests:** `aBoundTopMovesWithTheChest`, `anUnboundItemStays`,
  `RetainedDeform.anUnrefinedGarmentTakesItsDisplacementAfterThePlainSkin`.

### 10. Self-contact, still. Moderate. Protocol 29. Depends on 3.

*Built 2026-11-04, awaiting the user's look. As built, it differs from the text below in these ways:*
- *No list of limb pairs: any two parts may press on each other, and the distance along the skin decides. The parts are 14
  (`physics::part`): the torso (with the collar, the pectorals and every bone of no limb), the head (with the neck and the face's
  bones), and on each side the upper arm, forearm, hand, thigh, shin and foot. A vertex's part is its strongest bone's, and a
  bone's its own or its nearest ancestor's (`physics::bodyParts`, `partOfBone`). `limbFilter` is not used: its arm is one limb
  from collar to forearm.*
- *The joint rule: each vertex has its distance along the unposed skin to the edge of its part, up to 5 cm (`kApart`). For two
  vertices of different parts, the two distances add up to no more than the way between them along the skin. A vertex meets a
  triangle only if every vertex of it is of another part and each one's distance added to its own reaches 5 cm. Measured on the
  unposed body, since a bent joint squeezes or stretches its own skin.*
- *Inside is behind the closest such face within 3 cm and within about 37° of its normal (the skin it may not meet leaves an edge
  it would otherwise be drawn to sideways), against the body as the pass starts. Each part's triangles are indexed apart, so a
  vertex searches only the parts whose bounds it is in.*
- *The midpoint is the overlap share of step 3 at a half: each side keeps half its depth from the round it first went in.*
- *It runs in the same still pass as props and people, and a body with nothing near it now runs that pass too.*
- *Measured (`fv_parity`, `cases/contact.json`): at rest nothing presses on Mirel (Genesis 9, 25,182 cage vertices) or
  Genesis 8 Basic Female (16,556). The knees folded 150° press 374 and 218 vertices, moving them up to 2.2 and 2.5 cm, the
  thigh and calf meeting between. The arms lowered 35° press the upper arms on the chest, up to 0.19 and 1.65 cm. The pass takes
  14-23 ms on the pool with nothing pressed, 19-31 ms with, once per pose stop; posing the cage for it, 2-4 ms on the
  owning thread.*
- *The switch is `figure.contact`'s `self`, on by default; a scene file's contact block without it opens with it off.*
- *Tests: `Contact.aKneelingThighMeetsTheCalfAtTheMidpoint` (a tube folded back on itself, 1 cm into itself),
  `Contact.neighboursAtAJointDoNotCollide` (a tube bent 60°: its inner skin folds into itself within 2 cm of the joint),
  `Contact.aBonesPartIsItsLimbsOrItsAncestors` (Genesis 8's and 9's names), `FvHost.contactSettingsSurviveTheSceneFileAndUndo`.*
- **From the design's list,** its first later item: thigh on calf in a kneel, arm against the torso, breast on the arm.
- **How:**
  - a vertex collides only with limbs it can't reach along the surface (`meshLimbs`/`limbFilter`, `fit/regions.hpp:42-45`), from a
    list of limb pairs that can touch;
  - both sheets move half and meet at the midpoint;
  - it runs in the contact still pass.
- **Tests:** `Contact.aKneelingThighMeetsTheCalfAtTheMidpoint`, `.neighboursAtAJointDoNotCollide`.
- **Look at:** a kneel and crossed arms.

### 11. Contact in motion, on the CPU. Hard. Depends on 8 and 10.

*Built 2026-11-05, awaiting the user's look. As built, it differs from the text below in these ways:*
- *What moves is only the soft flesh's particles, so it needs Soft flesh on (off by default) and dents only the lobes (breasts,
  glutes, belly, thighs). Without it, the still pass's dent fades out while a clip plays and back in after, and nothing dents in
  between.*
- *Contacts are found once a frame (`FleshTouch::find`, `figure/physics/flesh/touch.hpp`) as a plane per particle near something,
  from where its skin is and where it is; every substep holds it in front of them (`FleshSolver::setContacts`). A pressed particle
  may go 3 cm into the body (the back stop is 0.5 cm otherwise), and its lobe's volume target is -(1 - beta) V of the volume its
  presses pushed in.*
- *Limbs, the figure's own and other people's, are the ragdoll's capsules where the bones are, in either mode
  (`FigurePhysics::capsuleNow`, `restCapsule`). Of its own a particle meets another part's, and a joined part's only 5 cm or more
  from its part's edge (step 10's distances, `physics::partEdges`). A capsule's depth in the flesh at rest is allowed it: what
  its fit gets wrong. Another person's limb takes their softness share. Props are what the still pass meets; one whose triangles no pass has
  read yet (added while a clip plays) is met once one has, since they are read on the pool and not mid-frame.*
- *The handover: the still pass's channel fades out over 0.25 s when a clip starts or another figure moves near, and in over 0.25 s
  once a pass lands after the stop (`ChannelWriter::weigh`; a pass not after a hold still writes at once). The flesh's skin sinks
  into the dent as it fades in; a pressed particle keeps its place when its skin moves by a shape change, so the press passes to
  the channel with no doubled dent. A second after the skin stops, whatever still presses lets go over 0.25 s, so a press the
  still pass doesn't make (a capsule's) eases off rather than snapping at the 3 s sleep.*
- *A still figure's flesh doesn't answer something moving into it: it wakes with its own skin, not another's. The still pass dents it
  once that rests.*
- *Measured (`fv_parity`, `cases/touch.json`, the hip bobbing 2 cm at 2 Hz): at rest nothing presses on Mirel (1,216 particles) or
  Genesis 8 Basic Female (935), the arms at the sides included. Flexing the hips 110 degrees presses the belly (38 particles);
  folding the knees 150 degrees the thighs and glutes (58). A frame of the flesh with its own limbs is 0.4-0.6 ms on the app
  thread, against 0.23-0.4 without.*
- *Tests: `Soft.aHandOnTheChestDentsItWhileItMoves`, `Soft.aLimbInTheFleshAtRestIsAllowedThatDeep`,
  `Soft.aParticleMeetsNeitherItsOwnPartNorAJoinedOneByTheJoint`, `Soft.aPressBulgesItsLobeByTheContactsShare`,
  `Soft.theHandoverMovesNoVertexMoreThanHalfAMillimetreAFrame`, `Soft.aStillPressLetsGoWithoutAJump`,
  `Contact.playbackFadesTheChannelOutAndBackIn`. The plan's `aHandOnAThighDentsWhilePlaying` is the chest's: the test chest has
  no thigh.*
- **What collides:** lobe particles meet:
  - props;
  - other figures' capsules (kinematic capsules in Skeletal mode);
  - their own limbs, through step 10's filter and pairs.
- **One equilibrium with the still pass:** the lobe's volume target is −(1 − β)·V_dent, with the still pass's smoothing operator.
- **Handover at rest:** the still pass writes `contact:<body>`, and the channel and displacement crossfade over 0.25 s.
- **Tests:** `aHandOnAThighDentsWhilePlaying`, `theHandoverMovesNoVertexMoreThanHalfAMillimetreAFrame`.

### 12. Cloth on the unified solver: Settle parity on the CPU. Hard. Depends on 7.

*Built 2026-11-05. Gate G1 passed: every drape the same to the bit. As built, it differs from the text below in these ways:*
- *The CPU solver is `physics::cloth::Island` (`figure/physics/cloth/island.*`), built by `cloth::Model::build` from `cloth::Surface`s
  (`model.*`, `surface.*`). The collision grid is `physics::TriGrid` (`collide/tri_grid.hpp`; its build takes any face with
  corners, a mesh and a self flag), and the screw sweep is `physics::sweepAt` (`physics/sweep.*`). `Edge` is `cloth::Distance`,
  `EdgeKind` `cloth::DistanceKind`, `Tri` `cloth::Face`, `SettleOptions` `cloth::Options`. The code moved line for line, with only
  names changed, checked line by line against the old file.*
- *`dforce/solver.hpp` keeps dForce's names as aliases, `ClothBackend`, and `ClothSim`, which is now the island behind the seam. Strands,
  `fv_dforce_gpu`, the driver and `test_dforce.cpp` build unchanged; `dforce.hpp`'s forward declarations became aliases.*
- *No shared `World` of islands and no schedule as data: the cloth island keeps its own step loop, on the particle core
  (`physics/particles`) and the grid. A shared island type waits for a second particle island to share it with (strands, step 14)
  or for the GPU kernels (step 13).*
- *`fv_parity` reads `cloth::Model`'s distance rows and `cloth::Surface` for its stretch and drape reports. Each drape now carries
  `bits`, a hash of its positions, and `scripts/physics-gate/compare.py` counts the drapes that are the same to the bit.*
- *Gate G1, on the four `fv_parity` dForce cases:*
  - *the old tool at the step 11 build reproduced the G0 baseline (`repeatable`) on every number, and the tool with `bits` did too;*
  - *the moved solver gives all 19 drapes the same to the bit;*
  - *settle time x0.995 over all steps and x1.022 at worst, the old and new builds run in turn three times (the gate allows 1.1);*
  - *`dforce-compare.py` wasn't run: the headless renderer settles on the GPU solver, which builds from the same `Model::build` and
    `separateStart`, now the same to the bit on the CPU.*
- *Found, not fixed: the CPU island's search reach takes a vertex's own gap, not the model's largest (`Model::maxOffset`), which the
  GPU solver's reach takes. A member of the old `ClothSim::Impl` hid the model's and was never set. It's kept for parity, since a
  fix moves drapes and needs its own gate run.*
- *Tests: `Cloth.aTargetMovesWhatThePoseHoldsAndOneItCantTakeIsRefused`, `Cloth.dforcesSimIsTheIslandBehindItsSeam`,
  `TriGrid.aQueryReachesEveryFaceWhoseGrownBoxMeetsIt`. The 52 `Dforce.*`, 21 `DforceStrands.*` and
  `Physics.theStepDoesNotDependOnTheThreadCount` pass unchanged.*
- **What moves:** `ClothModel::build`, `TriGrid`, `collide`, `holdContacts`, `recoverLost`, `separateStart` and `sweepAt` move
  into `physics/cloth/` as the cloth-island builder.
- **`SettleMesh`** becomes `cloth::Surface`. `dforce/solver.hpp` forwards to the new headers, so `strands.hpp`, `test_dforce.cpp`
  and `fv_dforce_gpu.hpp` build unchanged.
- **`fv_parity` is ported first:**
  - the stretch metric over Distance rows, and the drape report over `cloth::Surface`;
  - the G0 baseline is recorded with the old tool, and the ported tool must reproduce it on the G0 build before it gates.
- **The seam:** `ClothSim` becomes a `World` particle island behind `ClothBackend`, and the `Dforce` driver is untouched.
  `ClothBackend::frame(seconds)` keeps today's meaning through this step.
- **Cloth's body** keeps dForce's four-influence linear skin, for parity.
- **Gate:** G1.
- **Look at:** nothing should change. The Kai Dress on Mirel drapes as it did.

### 13. Cloth on the GPU. Depends on 12.
- **13a. Spike. Moderate, and the plan's turning point.**

  *Done 2026-11-05: **go**. Every case under 8 ms a simulated frame, parity as today's GPU solver's with one cost (below). As
  built:*
  - *The harness: `fv_parity`'s dforce step writes what the solver is given as a job (`"job"`, `figure/physics/cloth/job.hpp`;
    `cases/cloth_jobs.json` writes eight: the She Is The Boss outfit and the Kai Dress on Mirel standing and striding, and the
    dress standing at strengths 1, 0.8, 0.6 and 0.5). `fv_cloth_bench` (`src/tools/fv_cloth_bench.cpp`, built with
    `FV_DFORCE_GPU`, headless, nothing of the app) settles a job on the CPU island and the GPU solvers, with GPU timestamps for the
    frame, the collision passes and the holds, and judges each drape by `cloth/report.hpp` (fv_parity's numbers) against the
    CPU's. `scripts/physics-gate/gpu_spike.py` runs the jobs in rounds and keeps each time's best.*
  - *The Kai Dress is 42,687 free vertices and 259,345 rows, not the 11k assumed above: 45 clusters of 1024.*
  - *The cluster solve (`cloth::buildClusters`, `clusterMain` in `shaders/dforce_cloth.comp.slang`, `DforceGpu::Options`, off by
    default, so the app's GPU path is unchanged):*
    - *Clusters are patches grown breadth first over the stretch and shear rows, up to 2,048 vertices with their ghosts and
      halo. Runs of the vertex order cut 23% of the dress's rows at 1024; grown patches 7%.*
    - *The crossing rows as the text above has them, coloured global dispatches, need 29 colours (the reach links 13-14) and
      made 122 dispatches a substep against today's 142: little gained. As one Jacobi pass a sweep (two dispatches), the dress
      hung looser (hem +1.2 cm at 512, stretch p99 1.30), and it was dropped. Built instead: **halo rows**. Both clusters of a
      crossing row hold it, each reading the other's end where it was at the sweep's start and moving its own by its share. A
      sweep reads one position buffer and writes the other, so a run is the same to the bit every time (it wasn't, reading and
      writing one). 9.7 dispatches a substep.*
    - *1024 is the size: at 512 the dress's hem is 1.7 cm lower than the CPU's, at 256 5.7.*
  - *Measured on an idle RTX 4080, best of three, every round the same to the bit (GPU ms a simulated frame, of which collision):*

    | | today's GPU solver | cluster solve | wall time of the settle, cluster (today's, CPU) |
    |---|---|---|---|
    | outfit standing | 10.4 | 5.8 (2.8) | 0.35 s (0.60, 1.21) |
    | outfit striding | 11.6 | 6.7 (3.7) | 1.26 s (1.94, 1.90) |
    | dress standing | 10.6 | 4.3 (1.3) | 0.45 s (0.74, 3.38) |
    | dress striding | 12.6 | 6.1 (3.1) | 1.46 s (2.21, 6.48) |

  - *Parity against the CPU island (hem drop; today's GPU solver's in brackets):*
    - *outfit standing: skirt +0.01 cm (-0.12), stretch p99 1.048 (1.048, CPU 1.065), 0 inside, the shirt as the CPU's;*
    - *dress standing: +0.61 (-0.97), top 143.6 as the CPU's, 0 inside;*
    - *the hem by strength at 1, 0.8, 0.6, 0.5: +0.61, -0.16, +0.03, 0.00 cm (today's -0.97, -0.71, -0.02, 0.00);*
    - *striding: skirt -3.1 (-3.4), dress +2.8 (+2.0), inside as the CPU's. In a stride every GPU variant is about 3 cm off the
      CPU, today's too: that is the GPU's collision code (no clearance budgets, no self-collision), not the clusters.*
    - *The cost: the dress's stretch p99 is 1.30 at strength 1 against the CPU's 1.22 and today's 1.24 (1.23 at 0.8 against 1.18
      and 1.19): the halo rows hold the clusters' seams a little looser. The skirt's is under G2's 1.07. G2's "hem 16 ± 1, top y
      139 ± 1" for the dress are older than today's CPU drape (14.1, 143.6).*
  - *Where the time goes now: the collision passes are half a cluster frame (1.3 ms standing, 3-3.7 striding, the same kernel
    as today's), the next lever. A cluster sweep runs 35 colours, a group barrier each, in 12 workgroups on the outfit (of the
    card's 76 SMs) and 45 on the dress. Each frame also costs the host about 7 ms (skinning the kinematic vertices, building the
    grid, uploading), which 13b's persistent posed cage takes to the GPU.*
  - *Run the bench only on an idle GPU: a game, or another session's renderer, made the same runs read 2-3 times slower.*
  - *Tests: `ClothClusters.theCutSplitsTheFreeVerticesAndRunsEveryRowOnce`, `.withAHaloACrossingRowIsHeldByBothItsClusters`,
    `.aClusterStopsBeforeItsGhostsTakeItPastTheMost`, `ClothJob.aJobReadsBackAsItWasWritten`.*
  - The cluster kernel on the SITB skirt and the Kai Dress settles.
  - Timed against today's 16 ms frame (`improvements.md:798`), with barrier phases and occupancy measured.
  - Parity measured: G2's subset (hem, stretch p99, inside count) on both, and the hem-by-strength table (`:652`), with crossing
    constraints in every stretch sweep.
  - **Go on** only if a simulated frame is under 8 ms and parity holds. The target is 2-4 ms *est.*
  - **Otherwise** Decision 16 applies.
- **13b. Settle on the GPU, in the frame. Hardest.**

  *First slice built 2026-11-05, awaiting the user's look: the drape no longer stops the app. Not in the frame yet, as the text
  below has it; a second queue instead:*
  - *The renderer asks the device for a compute queue beside its graphics one (`main.cpp`; a dedicated compute family on NVIDIA;
    a device without one starts as before and the cloth shares the renderer's queue). The GPU cloth solver runs on it
    (`DforceGpu::useQueue`), so any thread may drive it, and the driver settles it on the pool as it does the CPU's
    (`Dforce::pump`, `onThePool`): the application thread never waits on the GPU's cloth. One that fails goes to the CPU in the
    same job, an edit ends it within a frame, and its device memory is let go before its result is seen, so a figure removed or
    the app closed mid-drape waits a frame for it at most.*
  - *The cluster solve is on in the app (`DforceGpu::Options::clusterSize` 1024). Small pieces share a cluster now, so a cloth
    hair's cards don't take a workgroup each.*
  - *While a drape is on its way on the GPU, the still stops refining 8 frames after the last change (`setStillPaused`,
    `GltfRenderer::updateFrameCounter`), so the cloth's queue has the GPU. A move of the view draws as ever, and the drape's landing
    restarts the still as it always did. Without it the drape took 3.2 s beside a refining still, against 2.4 before.*
  - *The body is skinned on the pool for the GPU solver (`cloth::skin`); it made no measurable difference.*
  - *Measured with `scripts/physics-gate/drape_in_frame.py` (a headless renderer at 1280x720 with its stream read, Mirel in the
    Kai Dress standing; from dForce turned on to the drape in place), on an idle RTX 4080, against `FV_DFORCE_GPU_DEBUG=12` (a
    dispatch a colour on the renderer's thread, as before step 13) on the same build:*

    | | drape | the settle | frames meanwhile: median, 99th centile, longest |
    |---|---|---|---|
    | camera still | 1.81 s (2.34 before) | 0.77 s (1.43) | 32, 38, 46 ms (59, 59, 82) |
    | camera orbiting | 2.30 s (2.33) | 1.35 s (1.45) | 40, 52, 53 ms (50, 97, 415) |

    *Of the 1.8 s, 0.4 is the debounce and about 0.5 building the model and the buffers on the pool. G3's 1.5 s isn't met. While
    the view moves, the cloth shares the GPU with the path tracer: 19 ms of GPU a simulated frame against 4.3 alone.*
  - *Drapes after the change (`gpu_spike.py`): the skirt standing -0.02 cm from the CPU's hem, the dress +0.34 (stretch p99 1.28),
    striding as in 13a.*
  - *Tests: `Dforce.aGpuSettleOnAQueueOfItsOwnRunsOnThePoolAndAnEditDropsIt`, `.aGpuSettleOnThePoolThatFailsGoesToTheCpuInTheSameJob`,
    `ClothClusters.smallPiecesShareACluster`.*
  - *Not done of 13b: generic compute in `rs::GpuBackend`, the readback ring, the persistent posed cage and the kinematic skin
    from the joint packs, recording into the renderer's frame with a budget and its cost model, the device-loss guards' kinds, and
    gates G2-G4 in full. A device with one queue keeps today's slices on the application thread. The model's build (0.22 s) and
    the buffers (0.24 s) are still made per settle.*
  *Second slice built 2026-11-05: the solver kept between settles.*
  - *The driver keeps a figure's GPU solver from one settle to the next (`Dforce::m_gpuSim`, `ClothBackend::restart`). For the
    same garments, shapes and settings (`cloth::sameButPose`: only the target cage, the bones' matrices and gravity new) it keeps
    its model, its buffers and its kernels and puts the state back to the start (`DforceGpu::Impl::resetState`), so a pose edit's
    settle begins at once. A collider's rest cage counts as its pose too: a body's contact dents change it with every pose, and
    the model holds nothing of it but its copy, so it goes in as it is and the start is separated from it again. Other shapes (a
    dial turned) make the model again on the pool, with the kernels kept (`Kernels`: the layout, the nine pipelines, the
    command pool). It goes when dForce is turned off or the mode changes; one that failed isn't kept. A model made again says
    why in the log ("the model is made again: mesh 0's rest changed"). `FV_DFORCE_GPU_DEBUG` bit 16 makes a new one each
    settle, as before.*
  - *What the first drape's half second was: the model 0.18-0.24 s, its clusters, colours and start about 0.05, the buffers 2 ms,
    and compiling the kernels 0.18-0.21 s.*
  - *Exact: `fv_cloth_bench` settles each job on one simulation, then again through `restart`, then again with the body dented
    (a seventh of its rest cage 2 mm in) against a new simulation of the dented job. On the dress standing and striding and the
    SITB outfit, the restarted drape is the first's to the bit, and the dented one the new simulation's to the bit (and not the
    undented drape). Setup and settle on an idle RTX 4080: the dress 488 ms new, 238 restarted; striding 1,389 and 1,139; SITB
    369 and 289.*
  - *In the app (`drape_in_frame.py --still --again`: Mirel in the Kai Dress, headless 1280x720, idle GPU; the second drape after
    the hip turned 10 degrees, timed from the edit):*

    | | from the settle's prepare to its first frame | drape lands |
    |---|---|---|
    | first drape | 438-462 ms | 1.62-1.64 s |
    | the next, body contact on | 16 ms (228 with only the kernels kept, about 440 before) | 1.75 s |
    | the next, body contact off | 2 ms | 1.58 s |

    *The next drape's settle is longer than the first's (1.13 s against 0.72): the turn moves the body further, and its frames
    go in pieces.*
  - *Measured and not built: the kinematic skin on the GPU. The host skins in 0.8 ms a frame in the app (42 ms a settle; 0.2 in
    the bench), so it would save little. The host's real share is the collision grid: about 5 ms a frame in the app, 248 ms of the
    first settle's 717 and 411 of the next's 1,128 (0.9 ms a frame in the bench). That is the next thing to make cheaper.*

  *Third slice built 2026-11-05: the collision grid sized by its cells.*
  - *The grid moved out of the solver into `figure/physics/collide/sweep_grid.{hpp,cpp}` (`buildSweepGrid`, and the
    old build kept as `buildSweepGridReference`). Its table was sized from the entries (a face once per cell its sweep meets:
    110,000-313,000 a frame) while 7,000-9,500 cells are met, so every frame cleared, filled and copied 8-32 MB. Now it is sized
    by the cells met, at most an eighth full (2-4 MB), from the last frame's size, doubling when it fills, never past the old
    size; each entry's slot is kept for the placing (one hash lookup an entry, not two), and the faces' boxes are made on the
    pool. The cell hash gains MurmurHash3's finishing mix, host and kernel alike, so a fuller table's probes stay short (1.1
    slots read to find a cell, 1.2 to miss one, by `fv_cloth_bench --grid`).*
  - *Exact: each cell holds the reference's faces in the same ascending order (the kernels take the first of equally near faces,
    so that order is part of the drape; where a cell lies in the table is not). `fv_cloth_bench --grid` checks every frame of
    four jobs' transitions; the GPU drapes of three jobs keep their bits.*
  - *Measured: the grid 2.2-3.3x cheaper on the host; the GPU's collision pass about 0.2-0.3 ms a frame dearer (the fuller
    table). Settles on the kept solver (`fv_cloth_bench`): the dress 238 to 223 ms, SITB 289 to 280, the dress striding 1,139 to
    869. In the app (`drape_in_frame.py --still --again`, as above):*

    | | settle, of which the grid on the host | drape lands |
    |---|---|---|
    | first drape | 717 ms (248) to 538 (72) | 1.62 s to 1.55 |
    | a pose edit's (the hip turned 10 degrees) | 1,128 ms (411) to 848 (103) | 1.75 s to 1.48 |

  - *Tests: `SweepGrid.theGridHoldsTheReferencesCellsFrameAfterFrame`, `SweepGrid.everyFaceIsInEveryCellItsSweepMeetsInAscendingOrder`.*
  - *G3's 1.5 s: the first drape is 0.05 s over it; of its 1.55, 0.4 is the debounce, 0.2 the model.*
  - *Tests: `ClothSurface.sameButPoseLooksPastThePoseAlone`, `Dforce.theGpuSolverIsKeptBetweenSettlesAndGoesWhenDforceIsTurnedOff`;
    `Dforce.aSettleOnTheGpuGoesInSlicesAndAnEditDropsItAtOnce` restated (the solver is kept after a settle).*
  - *The kept solver holds its buffers while dForce is on, tens of MB for a dress; turned off, they go. G3's 1.5 s isn't met by
    the first drape (1.62 s: the 0.4 s debounce, the model's 0.2 and the grid's 0.25).*
  - Generic compute, the readback ring, the persistent posed cage, the shared kernels, the model uploaded once, and kinematic skin
    from the joint packs (`scene_residency.cpp:2766-2781`), all behind `ClothBackend`.
  - The adaptive budget with its cost model, and both early returns gated.
  - Gates G2 and G3, and G4's settle tests.
  - **Look at:** a drape lands within about 1.5 s, and the app keeps drawing.
- **13c. Live cloth with the figure. Hardest. Protocol 27.**

  *First slice built 2026-11-05, awaiting the user's look: live cloth follows a playing clip, on the GPU solver's own queue
  beside the path tracer, read back to the host and written as the drape morph as before. Back in the Wardrobe tab as dForce's
  Live switch (`dforce.mode` "gpu"); live on the CPU island stays off the panel.*
  - *Live never began under a clip: the figure's pump reports, every frame and with the bones, the meshes the pose's
    correctives move, and live mode built its simulation again for each changed mesh after a 0.4 s wait each change put off.
    Now a mesh changed with the bones, or a collider's (a dent, a dial on the body), is a rest shape the next step skins from in
    place (`ClothBackend::setRest`, the island's and the GPU solver's; a drape's rest is its morphed cage without its own drape);
    only a cloth's own shape changed with nothing moving rebuilds.*
  - *What that showed, a walk once live had settled (below): a step took 390 ms (up to 625) and the cloth moved 2.5 times a
    second. The step that follows a slow one meets a pose that has gone further, so it went in pieces (11.8 of the 12 at most),
    each a whole frame of 24 substeps.*
    - *A live step on the GPU now takes substeps of the settle's length (frameDt / substeps, 1.39 ms), as many as the time it
      is given takes, the remainder carried to the next: the cloth is as stiff at any frame rate (it was 24 substeps whatever
      the step's length). Pieces shared those out (154 ms a step), then went: a step is one frame.*
    - *One frame through all a late step's pose was worse (GPU frames of 159 ms, one of 1.15 s; the app at 39 fps): its grid
      covers the whole sweep and its collision passes grow with the motion. So a step that comes later than a step may simulate
      (now 1/30 s, was 1/20) carries the cloth with the pose through the rest, each vertex by its own blended skin at the two
      poses, velocity kept (`ClothBackend::carry`, `step`'s `late`), and simulates the last 1/30 s. The CPU island can't carry
      and slows as before.*
    - *Why 1/30 s: a step's collision passes grow with its length and so does each one's grid. Past about 45 ms a step beside
      the path tracer took longer than it simulated, so the next was longer still; at the 1/20 s cap the walk sat there with half
      its steps late. Below it steps shorten, towards one or two frames.*
    - *The drapes' deltas (the inverse skin, 3.7 ms) are made on the pool with the step; the app thread writes the morph alone
      (2.0 ms a landed step, was 4.6). A drape's rest moved under a step in flight shifts that step's deltas by as much.*
  - *Measured with `scripts/physics-gate/live_cloth.py` (Mirel in the Kai Dress walking in place: Mocap Online's Walk 01 Relaxed
    Loop IP, retargeted to Genesis 9; headless 1280x720 with its stream read; idle RTX 4080; `FV_DFORCE_GPU_DEBUG=32` times the
    solver's frames on the GPU), over 8 s, against the clip with dForce off:*

    | | clip alone | live on the GPU |
    |---|---|---|
    | frames: fps, median, 99th centile | 57.0, 17.4 ms, 27.9 | 57.3, 15.6 ms, 34.5 |
    | the renderer's GPU frame, mean | 9.4 ms | 10.4 ms |
    | cloth steps | | 202 (25 a second), 175 of them carried (0.7 ms each) |
    | a step's frame on the GPU | | 21.9 ms for 23.4 substeps; collisions 14.1 of it in 7.4 passes |
    | on the pool a step | | the grid 3.0 ms, the skin 0.9, the deltas 3.7 |

  - *The cloth's queue gets a quarter to a third of the GPU beside the path tracer, though the renderer leaves it idle half of
    each frame: the same frame alone is about 8.5 ms by the bench. On the renderer's own queue (`FV_DFORCE_GPU_DEBUG` 8) the app
    waited on every step (15 fps). Recording the step into the renderer's frame is what this points to.*
  - *Tests: `Dforce.liveStartsUnderAPlayingClipAndTakesTheBodysCorrectivesInPlace` (fails without the change: "live never began
    under the clip"), `Dforce.aLateLiveStepCarriesTheClothThroughWhatItCannotSimulate`; `Dforce.aLiveStepKeepsTheClockAtAnyFrameRate`
    restated for 1/30 s; vitest `sceneFile.test.ts` (a scene keeps Live on the GPU; one saved live on the CPU settles).*

  *Eased steps built 2026-11-06, awaiting the user's look (renderer 5a5fdad).* The user found the outfit's walk in Live
  "clunky". The Charming Witch outfit walking in 10TEST at 52 fps landed 15-20 steps a second (50 ms each), and each landed
  step's drape was written at once, so the cloth jumped every two to four frames and rode the skin rigidly in between.
  - *What's built: a landed step's drape is eased in from what is shown, a frame at a time, over as long as the step took (at
    most 0.1 s), so the next lands as it is in; one that lands mid-way goes on from where the cloth is (`Dforce::easeLive`).
    The settle that begins live is written at once. It costs 1.1 ms a frame on the app thread (the drape written), against
    1.0 ms a landed step; the cloth shows about a step later than it was simulated.*
  - *What a step costs, measured (`fv_cloth_bench` on an idle RTX 4080; the app's log while `scripts/record-scene.py`
    recorded 10TEST): 233 dispatches for 24 substeps, 5.9 ms on the GPU for the light copy (3,041 vertices) against 6.9 for the
    whole dress (24,330). The count of dependent dispatches, not the vertices, sets it, so the light copy didn't shorten Live's
    steps: 38 ms beside the path tracer against 52.*
  - *Tried and taken out: the cloth's queue at a higher global priority. NVIDIA offers a compute family only low and medium
    (the default); the frames' queue at low instead moved a step from about 50 ms to 40, within the runs' spread.*
  - *Tests: `Dforce.aLiveStepIsEasedInOverAsLongAsItTookNotAtOnce` (fails without the change: the drape jumps a whole step).*

  *A step in one dispatch, tried 2026-11-06 at the user's go and taken out; the light drape's rebuild made faster (renderer
  9c1e385), awaiting the user's look.*
  - *Tried: a whole frame (every substep, sweep, hold, tether and collision pass) as one dispatch, a workgroup a cluster, where
    no cluster shares a row with another (a light copy whole in one: the Charming Witch Dress's 3,041 vertices, positions alone
    in the 48 KB of shared memory, rows carrying their ends' inverse masses), and a second to put the pose's vertices where the
    frame ends. Against the dispatches a phase on the same cut, with the substeps' times passed from the host (the GPU's
    division rounded otherwise, and a walk then draped otherwise), its drapes were the same to the bit on four jobs (Kai and
    She Is The Boss light copies standing and walking, the Witch walking). But one SM runs the colours one after another:
    9.7 ms a frame on an idle GPU at 1,024 threads (16.5 at 256) against 4.75 for 233 dispatches over three clusters, and
    beside the path tracer 17.8 ms against 14.6 (the Kai light copy walking, `FV_DFORCE_GPU_DEBUG=32`); in 10TEST a step
    took 56-60 ms against 38 and the app fell from 52 fps to 47. The patch is kept outside the repo.*
  - *What that showed: beside the path tracer the GPU's time on the cloth is what counts, not how many SMs it holds (its queue
    gets about a quarter of the time), and on the light copy the CPU took as long: of a 35 ms step, 14.7 waiting on the GPU
    (the collision passes 10.6 of it, 1.9 alone) and 16.6 rebuilding the dress's 42,687 vertices from the copy.*
  - *Built, each part exact: the inverse skin on the pool (6 ms to 0.6); the nearest-face search skips a cell further off
    than the nearest face found so far (near a body's 33k faces in 3 cm cells it tried every face of the 27 cells about a
    point); keepOut indexes only the body's faces within reach of the cloth's box (2.8 ms to 0.9) and, given the copy, skips
    a vertex its face's corners already put further off than it reaches (42.7k searches to 25k). The rebuild: 16.6 ms to
    9.5; the Kai light copy's step 35 ms to 29, in 10TEST's Witch light copy 38 to 32 (23 steps a second, 52 fps).*
  - *Tried and taken out: the cloth on the frames' own queue (VK_KHR_internally_synchronized_queues), so its work runs
    between frames at the GPU's whole speed: the full dress in 10TEST went from 15-16 steps a second to 19-20, but the app
    from 52 fps to 47.6, and a step still waited 37 ms behind the frames in flight.*
  - *Tests: `Physics.surfaceIndexNearADenseSurfaceMatchesBruteForce`, `ClothLight.keepingOutWithTheCopyLooksOnlyNearTheBodyAndMovesTheSame`.*
  - *Next, if wanted: the step at the front of the renderer's frame (below), where it has the whole GPU for its few
    milliseconds and lands every frame; or the light copy's step in fewer GPU milliseconds (its collision passes).*

  *The collision passes a wave a vertex, built 2026-11-06 at the user's "continue" (renderer 9070649), awaiting the user's
  look; the step in the frame measured first and not built.*
  - *What the in-frame step rested on was wrong. In 10TEST's walk the renderer's own GPU frame is 4.4-4.8 ms of each 17.5,
    and with its frame cut to 64x36 (2.8 ms) the cloth's step on the GPU barely moved: the whole dress 39.5 to 31.1 ms, the
    light copy 16.7 to 14.7. The path tracer isn't what slows the cloth's queue; the cloth's own collision passes are (34.6
    and 13.0 ms of those steps), and in the frame they would cost the frame as much. The earlier "a quarter of the GPU" set
    the app's walk against a bench job of another kind.*
  - *Why the passes cost that: a free vertex met a cell's faces one after another on a thread of its own, every face's six
    corners read and two normals made before its box was tried, and the step's recovery (3 cm around every vertex resting on
    nothing, up to 64 cells) cost four passes alone. A light copy has a few thousand vertices: most of the GPU stood idle while
    each walked its hundreds of faces, so the Witch Dress's light copy (4,700 free vertices) cost as much as the dress (23,222).*
  - *What's built, each part the same drape to the bit:*
    - *before a pass and the recovery, each face's box where the pose has it then, a thousandth of a cm larger (and more far
      out), with its offset and layer (`boxesMain`): a vertex leaves a face whose box misses before reading its corners,
      and what passes is tried on the face's own box as before;*
    - *a wave a vertex (`collideWaveMain`, `recoverWaveMain`, where the device's waves are 32 lanes): the lanes look at 32 of
      the vertex's faces at once on those boxes, and meet the few that pass one after another in their order, every lane
      alike; a push moves the vertex and the faces after it among the 32 are looked at again. The recovery's nearest face is
      each 32's nearest, the first of equally near ones, as the thread's loop kept it. A garment meeting another's faces
      (off) keeps the thread a vertex. `FV_DFORCE_GPU_DEBUG` 256 runs the old way, for an A/B.*
  - *Exact: `fv_cloth_bench` on nine jobs (She Is The Boss standing and striding, the Kai Dress standing, striding and
    walking and its light copy walking, the Witch outfit standing and its light copy, the BBR Skirt walking) against a bench
    built from the commit before: every drape, its restart and its dented run the same to the bit.*
  - *Measured on an idle RTX 4080 (`fv_cloth_bench`, a frame on the GPU; collision passes and recovery):*

    | | before | after |
    |---|---|---|
    | She Is The Boss standing (9,488 free) | 6.74 ms; 3.64 | 3.52; 0.59 |
    | She Is The Boss striding | 7.62; 4.61 | 4.09; 1.10 |
    | the Witch outfit walking (23,222), its light copy (4,700) | 6.07; 3.29 / 5.97; 3.00 | 4.12; 1.29 / 3.57; 0.47 |
    | the Kai Dress's light copy walking (2,942) | 5.84; 2.72 | 3.67; 0.57 |
    | the Kai Dress standing (42,687: it filled the GPU already) | 4.62; 1.62 | 4.57; 1.59 |

    *Settles on the kept solver: She Is The Boss standing 281 to 174 ms, striding 975 to 628, the Witch light copy 257 to 154.
    In 10TEST's walk (the app headless at 1280x720, its stream read, 6 s, 55 fps throughout):*

    | | a step on the GPU: in all, passes, recovery | a step | steps a second |
    |---|---|---|---|
    | the whole dress | 34.7 ms, 21.6, 8.4 to 18.5, 13.7, 0.7 | 40.9 to 24.7 ms | 27 to 34 |
    | the light copy | 16.8 ms, 8.6, 4.4 to 7.3, 2.2, 0.3 | 30.5 to 21.6 ms | 28 to 35 |

  - *What a light step is now: 7.3 ms on the GPU and 2.7 on the host before it, then 10.4 rebuilding the dress from the copy
    on the pool, of which keeping it out of the body 9.0 (the body's faces filtered and indexed on one thread 2.4, the copy's
    corners and the dress's vertices searched 6.6). The whole dress is the GPU's: 13.7 ms of passes for its 23,222 vertices.*
  - *Next, if wanted: the light copy's next step on the GPU while the last is rebuilt (Hard: the live pump's job is shared
    between them); the whole dress's passes fewer where the cloth meets nothing (not exact).*

  *The next step begins while the last one's drapes are made, built 2026-11-06 at the user's go (renderer 35f89da), awaiting
  the user's look.*
  - *What's built: a live step on the pool says the simulation is free as soon as its positions are taken, and then makes
    its drapes from them, so the next step begins meanwhile (`Dforce::LiveRun`, `launchLive`): at most two in flight, one
    stepping and one making its drapes, landing in the order they began. What a run's drapes are taken against and read
    back through, each drape's rest and pose, it copies as it begins: the job's change with the next step's. A rest the
    pose's correctives move while a run is in flight shifts its drapes by as much when it lands, as the step in flight's
    were shifted before. A landed run is eased in over the time since the last landed, or since it began if later (as
    long as it took, when each waited for the last). A run of a simulation since made again lands and is dropped.*
  - *Measured in 10TEST's walk (as above, 6 s, the app at 55 fps throughout):*

    | | steps a second | the step on the pool (its drapes beside the next) | a step on the GPU |
    |---|---|---|---|
    | the light copy | 35 to 52 | 21.6 to 8.2 ms | 7.3 to 4.8 ms (shorter steps, 6.4 passes) |
    | the whole dress | 34 to 37 | 24.7 to 22.3 ms | 18.5 to 17.4 ms |

    *The light copy now steps nearly every frame, its drapes about two frames behind; the whole dress still steps about
    every other, its GPU's.*
  - *Tests: `Dforce.aLiveStepBeginsWhileTheLastOnesDrapesAreMade` (the next step begins while the first's drapes are held,
    a third waits, and a corrective raising the veil's rest meanwhile leaves it where it was simulated, 2 cm up; 3
    without the shift). `Dforce::beforeLiveDrapes` holds a run's drapes, for the test.*
  *The body cloth meets is the body drawn, built 2026-11-06 at the user's "try 1, I'll check how it looks", awaiting the
  user's look.* The user asked whether collision in a clip could be more accurate without adding latency. The cloth's
  kinematic sweep skinned every surface with dForce's four influences blended linearly, while the renderer draws the body
  with eight and dual quaternions (DAZ's share per vertex): at a bent hip, knee or elbow linear blending loses volume, so the
  drawn body stood up to 0.52 cm proud of the one the cloth was kept off (p99 0.25 cm in the long stride; 0 standing), against
  a cloth offset of 0.2 cm.
  - *What's built: `cloth::Surface` carries the drawn skin (`skinIndex8`, `skinWeight8`, `dualQuat`, `dualQuatShare`, from
    the cage skin `Cloth::prepare` already had), and `cloth::SurfaceSkin` skins it as `physics::skinLocal` does, through
    `physics::SkinBlend` (the blend `skinLocal` and `drapeDelta` used, made public). The CPU island's sweep, the GPU solver's
    kinematic skin and its late-step carry, and the light copy's collider all take it. A surface without those fields (a
    version 1 job, a test's) skins as before, to the bit. Job files are version 2; version 1 still reads.*
  - *Measured (`fv_parity`, Mirel, the long stride; `insideDrawn` counts cloth vertices behind the drawn body's faces,
    `"linearBody": true` runs the old body in the same build):*

    | | the old body: inside the drawn body | the drawn body | standing, both |
    |---|---|---|---|
    | SITB skirt | 194 | 0 | 0 |
    | SITB shirt | 63 | 41 | 2 |
    | Kai Dress | 205 | 9 | 0 |

    *Stretch p99 and hem within 0.02 and 0.35 cm of the old body's; the shirt's stretch max 1.95 to 2.84 on a few edges.*
  - *Cost: the skin on the host went from 0.47 to 1.21 ms a simulated frame (`fv_cloth_bench`, the SITB stride, cluster
    solver). Two exact savings took it to 0.75: a vertex all dual quaternion (a share of 1) sums only the linear blend's
    bottom row, and the GPU solver keeps its last two skinned poses (a frame's start is the last frame's end; a live step's
    move is measured from the poses it then simulates), so a pose is skinned once. Drapes to the bit with and without the
    keep. +0.28 ms a simulated frame on the pool, about 3% of a light copy's live step. The CPU island (the no-GPU fallback
    and fv_parity) settles 13-36% slower, its sweep skinning every substep.*
  - *Tests: `ClothSurface.theBodyClothMeetsIsSkinnedAsDrawn`, `ClothSurface.aDualQuaternionBodyKeepsABentJointsVolume`
    (a ring vertex half on each bone of a quarter-turned elbow keeps its 5 cm; linearly 3.54),
    `ClothSurface.withoutTheDrawnSkinTheFourBlendLinearlyAsBefore`, `ClothJob.aJobReadsBackAsItWasWritten` (the new fields).*
  - *Left: the flesh displacement (jiggle) in the body cloth meets. The lag behind the shown pose: below.*

  *The drape rides the body between steps, built 2026-11-06 after the user's look at the drawn body ("not perfect": 10TEST's
  walk, skin through the Witch Dress at the top of its slit and at a cuff), awaiting the user's look (renderer a059246).*
  - *Measured first. Settled at 10TEST's pose the dress has 61 vertices inside the drawn body, none deeper than 0.25 cm: the
    holes came from Live. A live step's drape is shown two to four frames after the pose it was simulated at, drawn by the
    dress's own skin, and its weights (spread over both thighs and the hip) don't follow a thigh swinging forward.
    `fv_parity`'s new `clip` step poses the figure at a clip's time, and a dforce step's `then` draws the settled drape at
    later times by each vertex's own skin, as Live does. 50 ms on, 794 to 1,042 of its 24,330 vertices were inside the body
    (518 to 722 deeper than 3 mm), at the swing leg's knee and thigh and the trailing calf; 100 ms on, 917 to 1,252.*
  - *Tried first, offline: solving toward the pose 50 ms ahead, extrapolated from the frame before (the clip's channels
    carried on linearly), went from 793 to 951, 808 to 62 and 1,042 to 658. The clip's frame-to-frame velocity is a poor
    guide that far ahead.*
  - *What's built (`figure/physics/cloth/ride.*`): what lies near the body rides it until the next step lands. Each step's
    drape is bound to the body's nearest faces where both lay, on the pool beside its deltas. Each frame the body is skinned
    at the pose shown, and a vertex within 3 cm of it is carried with its face, less from 3 to 8 cm, by its own skin alone
    further off; a held vertex keeps its skin. Through the ease it sets out from where it was shown as the step landed. The
    frame's positions go back through the dress's skin as its drape (`drapeDelta` for some vertices). With the body where
    the step met it, and where it was as the step landed, nothing changes.*
  - *Measured (`fv_parity`, the C++ ride against the dress's own skin; it gives the offline model's counts exactly):*

    | moment of the walk | own skin, 50 / 100 ms on | riding, 50 / 100 ms on | settled |
    |---|---|---|---|
    | 24.30 s | 794 / 917 | 35 / 43 | 36 |
    | 24.60 s | 809 / 1,019 | 109 / 122 | 63 |
    | 24.90 s | 1,042 / 1,252 | 51 / 71 | 38 |

    *The band: riding whole within 1 cm and gone by 3 left 139 to 331 vertices over 3 mm inside 100 ms on; 3 to 8 left 0 to
    14; wider, a vertex between the legs rode the other leg.*
  - *Cost (8 cores): a frame's ride 0.70 to 0.77 ms on the pool (20,700 riding vertices on 4,750 body corners); the morph is
    written every frame the figure moves, as the ease already wrote it every frame it eased. A step's bind was 15 ms, 12 of
    it the nearest-face search (a vertex 3 to 8 cm off tries every face that near), so between full binds, every eighth
    step, each vertex is found again on the face it had: 0.57 ms (20,602 of the 20,694 found again 50 ms on), a step's bind
    2.5 ms on average, beside its deltas on the pool.*
  - *Tests: `ClothRide.aVertexNearTheBodyTurnsAndMovesWithItsFace`, `ClothRide.aHintFindsEachVertexAgainOnItsFaceAndLooksForNoOther`,
    `ClothRide.itsCornersAreWhereTheBodysSkinHasThem`, `Dforce.aLiveDrapeNearTheBodyRidesItUntilTheNextStepLands` (fails
    without the change: the body came through the veil while the step was held, 1 cm by the fourth frame).*
  - *Left: the cloth's own motion still shows a step late (a fold, a swinging hem: only the body's motion is carried); a
    vertex newly within 8 cm rides from the next full bind; the flesh in the body cloth meets.*

  *The cloth tied to the body, built 2026-11-06 after the user's second look (the knee, thigh front and cuffs still
  clipped) and their ask for prior art, awaiting the user's look.*
  - *Prior art: games keep simulated cloth out of the body with a backstop about a reference that moves with the body
    (Unreal's Backstop beside its painted Max Distance, NvCloth's separation and motion constraints), solved every frame
    for the frame's pose. There the reference is the garment's own skin. Tight clothing is often skinned with the body
    under it masked, which the user ruled out.*
  - *Measured first: the app's log at a 4K viewport had steps of 80 ms (70-74 of them waiting on the GPU beside the path
    tracer), 11 a second, every one late: 63% of each step's motion carried by the dress's own skin, which took it into a
    swinging thigh, and the sided collisions kept what started a step inside in. `fv_parity`'s new `walk` (a dforce step's
    Live through a clip at a given cadence, on the CPU island, the late share carried as the GPU carries it; the CPU island
    now has that carry) counts the dress's vertices inside the drawn body after each step: about 40 settled.*
  - *What's built (`figure/physics/cloth/leash.*`, both solvers, the driver):*
    - *After every step (and the settle that begins Live) each simulated vertex within 8 cm of the body is tied to the
      body face it lies on (the ride's binding, found again on its face between full binds every eighth step).*
    - *Every substep, last, a tied vertex within its reach of where it was tied (2 cm if it lay within 1 cm of the body,
      4 cm more for each cm further) is held out of the face it is over, of its tie's and the two rings about it (as a
      resting vertex's contact is followed), by its gap. The outside is the faces' winding, so a vertex under its face by
      up to 3 cm (the pushOut rule the drapes are judged by) is pushed back out rather than kept in. The CPU island's
      `holdTies`, the GPU's `tieMain` (the faces across each side uploaded once).*
    - *A late step's carry takes a tied vertex with its face, as much as it rides (the ride's weight), the rest by its
      own skin.*
    - *What is drawn between steps is held the same way at the pose shown, after the ride.*
  - *Tried and dropped:*
    - *Ties bound once, to the settled drape: the skirt slides along a striding thigh, so most vertices were soon past
      their reach (1,804 inside over 20 steps against 2,058 untied).*
    - *A Max Distance from the tie: it held a veil on a figure turned over within 2.2 cm of the body
      (`Dforce.aLiveSimulationAtRestFallsTheNewWayWhenTheFigureIsTurned` failed). The hold only pushes out.*
    - *A backstop sphere under the face, as round as the body there: along a thigh it fell away from the faces beside;
      of the held vertices left inside, 84% were inside a face within 3 cm of their own.*
  - *Measured (10TEST's walk from 24.3 s, the Witch Dress, 8 cores), inside the body after each step:*

    | steps | untied, mean (worst) | tied, mean (worst) |
    |---|---|---|
    | every 90 ms, 1/30 s simulated, 63% carried (the 4K app) | 103 (215) | 71 (165) |
    | every 1/30 s, nothing carried | 61 (85) | 31 (57) |

    *Tied, what is left: at 90 ms, 40% at the right shin, hem that hung further off than any tie when the step began,
    which the leg swings into while the step is carried (none of it at 1/30 s); the rest in the creases under the bust
    and at the armpits, as settled.*
  - *Cost: the tie kernel 0.4 ms of a 6.5 ms GPU frame (the bench's new `--tie`, idle GPU, 20,669 ties, 5 live frames:
    nothing failed, the drape's numbers as untied); a step's re-tie 1-3 ms on the pool before the next step may begin
    (20 ms at a full search); the drawn hold up to 1.7 ms a frame on the app thread (the body skinned at the pose shown).*
  - *Tests: `ClothLeash.aTiedVertexNearWhereItLayIsHeldOutOfTheBody`, `ClothLeash.aVertexSlidOntoTheNextFaceIsHeldOutOfThatOne`,
    `ClothLeash.facesAcrossPairsTheFacesThatShareASide`, `ClothLeash.aLateStepCarriesTiedClothWithTheBodyNotThroughIt`
    (its untied half ends under the body), `Dforce.whatIsDrawnIsHeldOutOfTheBodyWhereAStepLeftItInside`.*
  - *Left: the steps at a 4K viewport. Only steps that keep up stop the shin; the light copy's steps do (52 a second).*

  *The body's capsule floor, built 2026-11-06 after the user's third look (the Witch Dress still inside the right thigh
  and the cuffs inside the hands, with the stockings off), awaiting the user's look.*
  - *Why: the faces' collisions are sided (a vertex goes back out the side it was last found on) and push back from 2 cm
    at most, and the recovery and the ties trust 3 cm behind the nearest face, beyond which that face is as likely the far
    side of the limb. So a vertex carried deep into a limb (a late step's own skin, a shin swinging into a hem) stays in
    for good, centimetres deep: the patches in the user's pictures. Games keep cloth out of the body with capsules inside
    it (Unity, PhysX and Unreal cloth): a capsule has one inside, so no side is read.*
  - *What's built (`figure/physics/cloth/capsules.*`): a floor fitted to the body surface the cloth meets, per skin bone:
    the cage vertices whose strongest influence the bone is, along their principal axis, in pieces about 8 cm long so a
    tapering limb is followed; each piece's capsule as thick as every body vertex allows, 0.3 cm inside the skin, its ends
    drawn in when that makes it thicker (a closed end binds a capsule that reaches it), its middle checked to lie in the
    body. Fingers, eyes and the like give nothing. Kelly's body gives 61 capsules. The ragdoll's own capsules (median
    radius, step 2) stick out of the thin half of a limb and weren't used. The floor is a collider surface of its own with
    no faces (`Surface::capsules`, `Model::capsules`, job files version 3), its vertices the capsules' ends skinned to the
    bone alone and posed through the body's slot mesh, so both solvers pose it with the body: every substep, after the
    collisions and before the ties, each free vertex inside a capsule is pushed out to the radius, 2 cm at most a substep
    (the island's `holdCapsules`, the GPU's `capsuleMain`); the faces' recovery then takes it the rest of the way, the floor
    lying within their 3 cm. `Cloth::capsuleFloor` (FV_DFORCE_NO_FLOOR=1 in the app and fv_parity) turns it off for an A/B.*
  - *Measured (fv_parity's walk, 10TEST's figure and dress on its Walk 01 clip from 24.3 s, the CPU island, 20 steps).
    `insideDrawn` counts only vertices within 3 cm of their nearest face, so it is blind to this failure: the walk now
    also counts `deep`, the drape's vertices inside a floor fitted to the body as posed, with or without one in the job.
    Deep after each step, mean (worst):*

    | steps | untied, without | untied, floor | tied, without | tied, floor |
    |---|---|---|---|---|
    | every 90 ms, 1/30 s simulated (the 4K app) | 30.9 (118) | 7.0 (17) | 11.8 (45) | 3.1 (16) |
    | every 1/30 s | 14.2 (33) | 7.5 (15) | 12.2 (27) | 5.8 (13) |

    *`insideDrawn` moves little (131.7 to 118.0 late untied, 80.2 to 76.5 tied): what was deep now lies in its band. The
    settled drapes are the same to within a few vertices (hem 5.02 to 5.00 cm, stretch p99 1.290 to 1.291).*
  - *Cost: the fit 45 ms a prepare on one thread, since put on the pool (each bone its own); the CPU island's step 4-9%
    slower (61 capsules a vertex a substep); on the GPU (`fv_cloth_bench`, the dress on Kelly in the walk's pose, the
    cluster solver, 24 substeps, beside the user's idle app) 4.64 to 5.11 ms a frame: 0.02 ms a substep. The settled drape
    within 0.01 cm of hem and 0.005 of stretch p99 of the one without.*
  - *Tests: `ClothCapsules.aFloorFittedToALimbLiesInsideItsSkinAndFollowsIt`, `.theFloorPosesWithItsBone`,
    `.clothALimbJumpsThroughIsPushedOutByTheFloorWhereTheFacesWouldKeepItIn` (fails without the floor: the sided faces
    keep all nine vertices a limb jumped through), `ClothJob.aJobReadsBackAsItWasWritten` (version 3).*
  - *Left: the drawn hold between steps (`Cloth::holdLive`) holds to the faces alone, not the floor; what is deep and not
    in a capsule (the creases under the bust, between capsules at the groin and the armpits); the capsule axis as the
    tiebreaker that would let the faces' recovery trust more than 3 cm.*
  - *The user's fifth look, with the stockings off (a thigh-shaped patch of skin through the dress's front panel, the floor
    on: its log said 59 capsules), reproduced headless (`scripts/record-scene.py` on 10TEST at 2160x1395 with the Underwear
    and Boots hidden; with them on, nothing showed, their faces a second barrier at the leg). The harness said what the
    patch is: at the late cadence 118 vertices a step lay in the body within 3 cm with the floor on (`insideDrawn`), 554 of
    them tied and "near their face". The floor leaves a vertex under the skin within the faces' 3 cm, but nothing took it
    the rest of the way that step: a tie holds only over its own face and the two rings about it, which a carried vertex
    slides past; the passes keep the side a vertex was last found on; and the recovery ran only at a frame's start, after
    which the carry took the vertex in again, so every step's drape, what is drawn, was the inside one. Built: the recovery
    runs at the frame's end too, whatever face a vertex rests on (`recoverLost(true)`, the GPU's `recoverAny` push
    constant), so a frame is read outside the body. The walk, inside within 3 cm, mean (worst): late untied 118 (381) to
    26 (39), tied 76.5 (193) to 24.3 (47); every 1/30 s untied 97.5 to 25.1, tied 65.3 to 29.1; deep 7.0 to 1.1 and 3.1
    to 0.6. The settled drapes keep their hem; the 1/30 s stretch p99 1.296 to 1.305. Cost: a second recovery pass a
    frame, 0.34 ms on the GPU by the bench's earlier number. The jump test now expects the jumped frame itself to drape
    outside the skin.*
  - *The user's fourth look, with the stockings on: the stockings' weave through the dress wherever it hugs the leg, and the
    trailing wedge shoe through the hem. Neither is the solver's: the Charming Witch outfit is one worn item of five parts,
    and an item any part of which mounts on a bone (its hat, its necklace) is of kind Prop (`kindOf`,
    `figure_wardrobe.cpp`), which the host's `collidesWith` left out of the simulation, stockings and shoes with it. Worn
    props collide now (anatomy and hair still don't), as DAZ collides with every visible object; a prop much finer than the
    cloth is met as a coarse copy as before. The kind itself is still the item's, not each part's.*
  - *The user's fifth look (a cuff through the hand, a sleeve over it, the thigh; with light cloth at 20% playback) and
    their ask for a framework that works: Live's proxy of the body, as games meet it (`physics/cloth/proxy.hpp`), built
    2026-11-06 and left off (`Cloth::liveProxy`, `FV_DFORCE_PROXY_LIVE=1` for an A/B by eye). The body is met as its
    capsule floor alone, its faces out of the simulation and the drawn drape held out of them each frame (`leashAll`);
    what lies within 1 cm of the skin at rest is held to its skin, freed over the next; stockings under the cloth join the
    body as its offset. Measured on the walk (fv_parity's `"live": true`, the Witch Dress at Keep 0.767, 20 steps every
    90 ms, drawn inside within 3 cm over the walk): the proxy 1,240, 1,203 as light cloth; the faces 369 and 426. Its
    first build kept each vertex on the face it had between full binds, as the other Live jobs do, and with nothing
    keeping the cloth near its faces drew 14,271; a proxy job binds afresh each step (1-3 ms). Of what is left, 842 is held
    to the skin, carried into the body's creases (collars, under the bust, shoulders) by the garment's own skin; drawn
    where the body's faces carry it, as many. Two more tries taken out for no gain: the hinted bind walking to the nearest
    face (5,283), and a finer floor (flat limbs floored side by side, 92 capsules for 61: the faces' walk 369 to 389).
    Kept for every Live job: the drawn hold pushes all the way out at once (it stopped at 2 cm). Neither path showed the
    thighs or the cuffs the user sees: the walk is the CPU island, read only at its steps. The next look is the app's
    own frames on the GPU (`scripts/record-scene.py`, whose replays now restore the scene's physics, contact and soft
    flesh, `render-scene.py`'s `restore_args`), not this harness.*
  - *Not done of 13c: the step recorded into the renderer's frame with a budget; the flesh in the body cloth meets, and the
    drape written as the mesh's displacement on the GPU, with no readback; collision passes where the cloth meets the body
    rather than by its fastest vertex; the island's fixed substeps and carry; G2's re-baseline and G4's live-clock tests in
    full. A rebuild still settles first (1.5-2 s) while the clip goes on.*
  - Live writes the garment's displacement and bakes at sleep. It replaces Live GPU.
  - Live on the CPU stays, on the CPU island, as the reference and the no-GPU fallback (`fv_host_scene.cpp:1006-1015`).
  - `sceneFile.ts` keeps `dforceMode` "live" again (`:159-160`), and `dforce.live` sets Decision 8's clip rule.
  - Cloth's body becomes the drawn skin (8 influences + dual quaternions) plus the flesh displacement at the same substep. That
    changes parity, which is re-baselined against G2 here.
  - `dforce-compare.py`'s modes are updated.
  - G4's live-clock tests.
  - **Look at:** a dress follows a clip, and the ragdoll.
- **13d. The GPU solver's gaps. Hard.** `triNext`, clearance budgets and self-collision move into the kernels
  (`improvements.md:543`).

  *Cloth against cloth built 2026-11-05 and left off (renderer 7c550d2): unfinished.* The user's BBR Skirt (Meshitup, on HID
  Kelly) is a plaid skirt over a lace petticoat on one collision layer; on the GPU, which met only the pose's faces, the petticoat
  showed between the pleats in a walk.
  - *What's built: a garment meets another garment's faces, as on the CPU island (the same side rules), their grid made each
    frame from where the cloth was at its start and looked for between there and where the vertex is; a collision pass reads them
    from a copy of the positions taken as it begins (`snapMain`), so a drape is the same to the bit run to run. A side is trusted
    only where the vertex lay over or under the face at its last pass: without that the walk blew the skirt apart (GPU frames of
    0.5-8 s). `Options::clothCollide` (off); `FV_DFORCE_GPU_DEBUG` bit 64 turns it on, 128 with a garment's own faces (Self Collide).*
  - *Measured (`fv_cloth_bench`, `figure/tools/cases/cloth_jobs_bbr.json`; `wrongSide` counts a garment's vertices on the other
    side of the other than as made):*

    | | off (as before) | other garments' faces | and a garment's own |
    |---|---|---|---|
    | BBR standing: wrong side, plaid / petticoat | 703 / 888 | 21 / 12 | 21 / 11 |
    | BBR walking: wrong side; stretch p99; inside the body | 805 / 991; 1.04; 0 | 671 / 667; 1.61; 26 | 103 / 106; 1.07; 0 |
    | She Is The Boss, stride: the skirt's hem; inside | -5.8 cm; 0 | as off | -12.2; 45 |
    | Kai Dress standing | as before, 4.6 ms a frame | as off (one garment) | torn apart, 887 ms a frame |

    *The CPU island's BBR walk crosses 239 / 299. A frame on the GPU costs 2.5-3 ms more with it on (the BBR Skirt).*
  - *Not known: why the walk stretches without a garment's own faces, and why those tear the Kai Dress. Off, every drape is the
    same to the bit as before.*
  - *Runs on the user's PC: the broken versions held the GPU for seconds a frame and lagged the desktop; new kernels run first on
    the smallest job, with the long-frame line watched.*

  *Cloth against cloth finished 2026-11-06 at the user's go (renderer 389d10e), on by default (`Options::clothCollide`; `FV_DFORCE_GPU_DEBUG` 64
  leaves it out, 128 a garment's own faces), awaiting the user's look. Found with the bench's switches, one mechanism at a time:*
  - *The walk's stretch (and the stride's skirt 6 cm lower with 45 vertices in the body) was over-correction: a cloth face
    pushed a vertex up to the body's 2 cm cap, several faces in one pass, and both sides of a cloth-cloth contact each applied
    the whole correction, so vertices were thrown through the body and the side rule then pushed them the wrong way from
    there. With the push capped at 0.25 cm the stride draped as with cloth collision off; with each side taking half, so did
    BBR's walk, at 72/87 vertices on the wrong side (every pass).*
  - *The Kai Dress's tear was another thing. `fv_cloth_bench --trace` (the GPU settle a frame at a time, and after each the
    cloth faces under the cloth's vertices, beyond the two rings a vertex never meets) showed the dress crumpling onto itself
    from its sixth frame with cloth collision off: 5,000 of its 42,687 vertices within the 0.2 cm gap of an own face, 20-30
    faces on one vertex. Met every pass, those crumples jammed: each push rewrites the vertex's velocity, 30 of them a pass
    stopped the fabric where it was, the falling dress piled onto the clump (2,017 faces on one vertex by frame 10) and the
    stretch rows tore. One push a pass against whichever face came first still jammed it (the direction changed each pass).
    `--self` says the dress isn't folded onto itself as made (0 within the gap at the start).*
  - *What's built is the CPU island's rule, in the wave kernel: every fourth collision pass looks around for cloth faces (the
    cells from where the vertex was at the frame's start to where it is), and the face a vertex comes to rest on is kept and
    met alone on the other passes (`clothContact`), which keeps two layers apart with a push the same way each time; each
    side of a cloth-cloth contact takes half the correction, and a side is trusted only where the vertex lay over or under
    the face at its last pass. The look-around alone, without the kept face, lost most of BBR's gain (504/567).*
  - *Measured (`fv_cloth_bench`, idle RTX 4080; with cloth collision off every drape is the same to the bit as before):*

    | | off: wrong side; a frame | on: wrong side; a frame | the CPU island |
    |---|---|---|---|
    | BBR Skirt standing, plaid / petticoat | 703 / 888; 3.08 ms | 216 / 225; 3.17 | |
    | BBR Skirt walking | 805 / 991; 3.13 | 287 / 337; 3.20 | 239 / 299 |
    | She Is The Boss striding: skirt's hem, inside the body | -5.8 cm, 0; 4.13 | -5.7, 4; 4.21 | -2.6, 0 |
    | Kai Dress standing: hem, stretch p99 | 14.5 cm, 1.28; 4.55 | 14.5, 1.28; 5.47 | 14.1, 1.22 |
    | the Witch dress standing; its light copy | 4.11; 3.28 | 4.27; 3.33 | |

    *10TEST's walk (as above, 53 fps): a live step 22.3 to 26.8 ms on the whole dress (33 steps a second), 8.2 to 9.8 on the
    light copy (50).*
  - *Also: `FV_DFORCE_GPU_DEBUG` 512 stops a simulation after a frame over 250 ms, for trying a kernel that may run away.*
  - *Not done: the cloth's grid is made on the host from where the cloth was at the frame's start, not on each look-around
    pass as the CPU's is (a layer closing fast within a frame may be met a pass late); vertices keep no clearance budgets.*

  *Collision copies built 2026-11-05.* The user's Charming Witch outfit (Pretty3D, on HID Kelly) cost five times the dress
  alone in Live: its necklace, underwear and boots, Cloth off, were colliders of 306k triangles against the body's 33k, the
  necklace's 150k in 262 links of 2.8 mm under the neckline, and a cloth vertex meets every face in the cells around it.
  - *What's built: a collider much finer than the cloth (twice the faces its area needs at the cloth's mean edge) is met as a
    coarse copy (`figure/physics/cloth/coarse.cpp`, meshoptimizer's simplifier, its error absolute, small pieces pruned). The copy
    is measured, not taken on the simplifier's word (it said 1 mm where a sphere's copy sank 1.4): the farthest of the original's
    colliding vertices from its faces, which goes on its collision offset, so the cloth keeps out of the original. One that lies
    over twice the error asked (a quarter of the cloth's edge) is made again within half of it: pruning dropped the chain's links
    whole. The body isn't copied. Copies are kept by the shape they were made from (`Dforce::m_coarse`), so a rebuild for the same
    shapes doesn't pay the 188 ms again on the app thread, and live reshapes a copy in place through the vertices it kept
    (`Job::slotKeep`). `Dforce::coarseColliders`, and `fv_parity`'s `"coarse": false`, for an A/B.*
  - *Measured on the outfit, standing (`fv_parity`, HID Kelly; `fv_cloth_bench` on an idle RTX 4080, the dress's frames alone):*

    | | the dress alone | the outfit as it is | the outfit, copies |
    |---|---|---|---|
    | colliders' faces | 32,736 | 338,600 | 59,505 |
    | a GPU frame; a settle on the GPU | 6.9 ms; 0.44 s | 90.2 ms; 3.7 s | 11.4 ms; 0.62 s |
    | CPU island: hem, stretch p99, inside the body | 5.02 cm, 1.290, 0 | 4.97, 1.289, 4 | 4.99, 1.291, 2 |
    | the dress through the real underwear (wrong side), standing / walking | | 2 / 5 | 2 / 6 |

    *Necklace 150,008 faces to 6,031 (0.54 mm off), underwear 105,440 to 13,404 (0.43 mm), boots 50,416 to 7,334 (0.86 mm). In
    the app before: 115-215 ms a cloth frame beside the path tracer, 5-9 live steps a second.*
  - *Tests: `ClothCoarse.*` (6: a sphere, a chain of links, cloth and coarse colliders left alone, only faces that collide, the
    same copy posed anew), `Dforce.aWornItemMuchFinerThanTheClothIsMetAsACoarseCopyThatLiveReshapesInPlace`.*
  - *Fixed 2026-11-06 (renderer ec719c8): in the app's Live job (the walk's pose, its correctives and soft flesh) the
    necklace's thin wire rings folded flat even within an eighth of the error, every copy lay too far off, and the necklace
    went in whole: 204k collision faces, against 68k now. Copies are made down to 1/32 of the error, and one that comes out
    empty is tried finer too. There it is 13,802 faces, 2.8 mm off (the cloth keeps that much further from it); at the light
    copy's edge 5,180, 0.7 mm. Test: `ClothCoarse.aChainOfThinWireRingsIsCopiedWithEveryRing` (fails at 1/8).*
  - *Not done: a light copy of the cloth itself, its detail carried on it (asked about, the next step if wanted).*

  *Light cloth built 2026-11-06 and left off (renderer 70ebd30): a cloth simulates as a coarse copy of itself.*
  The user asked for "a simplified virtual copy of each item" to run physics on.
  - *What's built: the copy is made of the cloth's own vertices (meshoptimizer with even faces, the strength in its error),
    so each keeps its settings and skin, its faces its polygons. Every vertex of the cloth rides on a face of it, found along
    the cloth's own edges (a pleat rides on its own fold), at fixed weights and an offset in the copy's frame there: exact at
    rest and under a rigid move. dForce simulates the copy in the cloth's place (`Dforce::lightCloth`, off), writes every
    vertex's drape from it and keeps held vertices on their skin; live reshapes it in place; copies are cached by shape, and
    the colliders are then copied as fine as the copy. `fv_parity`'s `"light"`.*
  - *Measured (CPU island, standing):*

    | | as it is | its quads as triangles | copy, faces 1 cm | copy, faces 2 cm |
    |---|---|---|---|---|
    | Kai Dress (Mirel): vertices simulated | 42,687 | 42,687 | 11,955 | 3,041 |
    | its hem's drop; stretch p99; vertices inside the body | 14.1 cm; 1.22; 0 | 7.0; 1.19; 0 | 4.1; 1.13; 0 | 2.3; 1.09; 141 |
    | Charming Witch Dress (HID Kelly): hem; stretch p99 | 5.0; 1.29 | 2.9; 1.18 | as it is (0.93 cm) | 2.1; 1.08 |
    | settles: Kai Dress, Witch Dress | 3.5 s, 4.0 s | | | 0.84 s, 1.25 s |

  - *Why it hangs stiffer: half is shear. The cloth's quads carry soft shear diagonals; a copy of triangles has every side a
    thread, and a triangle of springs can't hold the weft stiff with the bias soft (the springs that hold the weft resist
    shear too). The rest is resolution: the full cloth stretches 22-29% at its 99th centile, the copy 5-9%. At 2 cm the
    copy's faces also cut into the body where it curves.*
  - *2026-11-06, after "continue with the cloth sim" (renderer 2e7bc35): a cloth mostly of quads is copied by collapsing rings
    of its own quads (every other ring a pass, none beside one collapsed or that would fold a face, hems and held rows kept),
    so the copy keeps soft shear diagonals; what rides on it is moved out of the body where its faces cross a curve
    (`keepOut`). Kai Dress standing at 2 cm: hem 9.1 cm (triangles 2.3, as it is 14.1), inside the body 0 (was 1,274);
    walking 8 (as it is 11). The Witch Dress still hangs 1.7 against 5.0: softening the copy's bending 64 times moved it
    0.03 cm, so what's left is mostly the full cloth stretching. Still off: `FV_DFORCE_LIGHT=<cm>` turns it on in the host.
    Recorded headless in 10TEST, walking: the light copy close to the cloth by eye, a little shorter, its bell sleeves
    stiffer; 52 fps against 51, Live's first settle 1.6 s against 3.5.*
  - *2026-11-06, the user's pick (protocol 30): a Light cloth switch in the Wardrobe tab, under dForce's Live, for a figure
    whose dForce is on. `dforce.light {prop, on}` (`Dforce::setLight`: the drape made again that way, as a mode switch makes
    it; live, the simulation), the `dforce/<prop>` topic's `light`, one step to undo and redo, and the scene state's and file's
    `dforceLight` (absent, as in a file from before it: off). `FV_DFORCE_LIGHT=<cm>` still turns it on at another width.
    Tests: `Dforce.theLightClothSwitchDrapesAgainTheOtherWayAndOnlyWhenItChanges`,
    `FvHostWardrobe.LightClothIsPublishedUndoneAndSaved`, vitest `sceneFile.test.ts`. Built, awaiting the user's look.*
- **13e. Flesh and moving contact on the GPU. Moderate.** Only if steps 8 and 11 measured them over budget on the CPU.

### 14. Strand hair onto the core. Moderate. Depends on 12.
- **What moves:** strands become a particle island on the core.
  - Their chain is leader Distance rows, solved root to tip with the root side held: today's follow-the-leader step as a
    constraint kind.
  - Their distance field becomes a world `Sdf` shape.
  - What is strand-specific stays in `hair/` as its builder and driver: the simulated points every few centimetres, with the rest
    following their span (`strands.hpp:10`), and the strand sleep counts.
- **Colliders:** it collides with the drape, not with the conforming cloth.
- **Tests:** the 21 `DforceStrands.*` stay unchanged, and are the gate. Toyen Long Hair's job stays within today's 0.55 s
  (`improvements.md:616`), measured once.

*Built 2026-11-06 at the user's go (renderer 3bf55b2), the same drape to the bit; nothing to look at.*
- *What moved, its arithmetic as it was:*
  - *the hair island to `figure/physics/hair/strands.{hpp,cpp}` (`physics::hair::settle`, `StrandSet`, `StrandOptions`):
    the simulated points every few centimetres, the step, the strand sleep counts and the span-follow at the end;*
  - *each span's placement to the core's follow-the-leader row, `particles::projectLeader`, beside the distance and attach
    rows (the span's leaning towards its authored bend stays the hair's: it is the row's direction);*
  - *the distance field to `physics::DistanceField` (`physics/collide/distance_field.{hpp,cpp}`), a shape of the core built
    from surfaces at their posed shape; its query stays inline in the header, so the hair's hot loop is as it was. There
    is no shared World yet to hold it;*
  - *the strand step's small vector type to `physics/p3.hpp`, shared with the field.*
- *`figure/dforce/strands.hpp` keeps the old names as aliases (`dforce::settleStrands`, `StrandSet`, `StrandOptions`) for
  the driver, `fv_parity` and the tests until step 15; `figure/dforce/strands.cpp` is gone.*
- *Gate (`figure/tools/cases/hair.json`, new: Toyen's dForce Long Hair on Addy Florence, 7,763 strands, 811,860 points;
  `fv_parity`'s hair report now carries the drape's `bits`), two runs each against a build from the commit before:*

  | | before | after |
  |---|---|---|
  | the drape's bits | 6ee4d81ee0f63f69 | the same |
  | the settle | 184, 183 ms | 191, 174 ms |
  | the job as the app runs it; its longest call on the main thread | 610, 596 ms; 373, 366 | 630, 593 ms; 386, 373 |

  *The job was already 0.6 s before the move, not the 0.55 the plan quotes: the plan's figure is from 10-31.*
- *Not done: it still collides with the conforming cloth, not the drape. Meeting the drape means the hair waits for the
  cloth's settle, so a figure with both would land its drape later by the hair's settle (about 0.2 s for Toyen, on top of
  the cloth's); left for the user to choose.*
- *Tests: the 21 `DforceStrands.*` unchanged, and `Physics.aDistanceFieldKeepsAPointItsGapOffASurface` (the field alone:
  a point near a floor goes to its gap along the normal, one under it comes out from as deep as it reaches and no deeper,
  one far off or past the box is left, and a floor with Collide off isn't there).*

### 15. Retire dForce. Easy. Depends on 13b-13d and 14.
- **Deleted:**
  - `figure/dforce/solver.*` (the forward included), `src/fv_dforce_gpu.*` and `shaders/dforce_cloth*.slang`;
  - `FV_DFORCE_GPU` (`CMakeLists.txt:66, 235-237, 347-348, 362-363`, `native/setup.ps1`), which becomes `FV_PHYSICS_GPU`.
- **Ported:** `fv_parity.cpp` and `test_dforce.cpp` include the physics headers.
- **Moved:** `skin.*` goes to `figure/physics/`. The `Dforce` driver becomes `physics::Cloth` on `StillPass`.
- **Kept:**
  - the Live CPU mode, on the unified CPU island;
  - `figure/dson/dforce.*`, `clothSettings`, and every wire and scene name;
  - `features.dforceGpu`, with `physicsGpu` added beside it.
- **If 13a failed (Decision 16):** today's per-colour schedule runs on the shared kernels and the unified model in
  `src/fv_physics_gpu.*`, so the same deletions hold.
- **Docs:** `fv_host.hpp`'s dForce notes and `CLAUDE.md`'s dForce lines are updated.
- **Gate:** G5.

*Built 2026-11-06 at the user's go (renderer f6ce6cd), the same drapes to the bit, CPU and GPU; nothing to look at. `figure/dforce/` is gone.*
- *Nothing was deleted outright: since 13a the GPU solver in `fv_dforce_gpu.*` and `dforce_cloth*.slang` was the physics
  core's cloth on the GPU (clusters, waves, cloth meeting cloth), so it moved and was renamed instead. Where each piece went:*

  | was | now |
  |---|---|
  | `figure/dforce/skin.*` (`dforce::drapeDelta`, `SkinPose`, ...) | `figure/physics/skin.*`, `physics::` |
  | `figure/dforce/solver.*`: `ClothBackend`, `ClothSim` and the old names | `figure/physics/cloth/backend.*`: `cloth::Backend`, `cloth::CpuBackend`; the aliases (`SettleMesh`, `SettleOptions`, `ClothModel`, `Edge`, `Tri`, `skinMesh`, ...) gone, callers on `cloth::Surface`, `cloth::Options`, `cloth::Model`, ... |
  | `figure/dforce/dforce.*`: `dforce::Dforce`, `Mode`, `channelOf` | `figure/physics/cloth/cloth.*`: `physics::Cloth`, `ClothMode`, `clothChannel` |
  | `figure/dforce/strands.hpp` (aliases) | gone: `physics::hair::settle`, `hair::StrandSet` |
  | `src/fv_dforce_gpu.*`: `DforceGpu` | `src/fv_physics_gpu.*`: `ClothGpu` |
  | `shaders/dforce_cloth.comp.slang`, `dforce_cloth_io.h.slang`: `DforceModel`, `DforceEdge`, ... | `shaders/physics_cloth.comp.slang`, `physics_cloth_io.h.slang`: `ClothGpuModel`, `ClothGpuEdge`, ... |
  | `FV_DFORCE_GPU` (CMake, `native/setup.ps1`), `FV_DFORCE_GPU_DEBUG` | `FV_PHYSICS_GPU`, `FV_PHYSICS_GPU_DEBUG` (the scripts that set it too) |

- *Kept under "dforce", as naming DAZ's content rather than the solver: the wire (`dforce.*`, `wardrobe.cloth`, the
  `dforce/<prop>` topic, `features.dforceGpu`), the scene file's `dforce`, `dforceMode`, `dforceLight` and `worn[].cloth`, the
  `dforce:<mesh>` channels, `figure/dson/dforce.*`, `FV_DFORCE_LIGHT` (the `dforce.light` switch's width), the
  `Dforce.*` and `DforceStrands.*` test suites, and the `dforce:` and `dforceGpu:` timer labels, which
  `scripts/physics-gate/*.py` read.*
- *Not done as written:*
  - *The driver is not on `StillPass`. Its settle drops a stale job within a frame (`ACancelledSettleEndsWithinAFrame`),
    runs the hair's settle beside the cloth's, takes the GPU solver a slice a frame on the owner's thread and falls back to
    the CPU; `StillPass` lets a stale result land and runs again. Moving it would change that behaviour for no gain, so
    the driver keeps its own schedule.*
  - *`features.physicsGpu` isn't added: nothing would read it, and `dforceGpu` says the same.*
  - *The shared `.h.slang` projections (rule 1) were never written: the GPU kernels are their own code, held to the CPU
    island by the gates of 13a-13d, not by shared source.*
- *Gate G5:*
  - *No include of `dforce/solver.hpp` or `fv_dforce_gpu.hpp` remains, nor any `dforce::` name.*
  - *The wire unchanged: the only string literals that changed are the two env var names and the "built without" error,
    which the app doesn't read.*
  - *The drapes, against tools built from the commit before:*

    | | drapes | before | after |
    |---|---|---|---|
    | `fv_parity` on the CPU: `dforce_skirt` (SITB standing and striding), `dforce_dress` (Kai) | 8 | | the same bits |
    | `fv_parity`: `hair` (Toyen Long Hair) | 1 | 6ee4d81ee0f63f69 | the same |
    | `fv_cloth_bench`, GPU cluster solve: SITB standing, SITB walking light, BBR standing, Kai standing | 7 | 4.02, 3.87, 3.16, 5.46 ms a frame | the same bits; 4.02, 3.92, 3.22, 5.59 |

  - *`dforce-compare.py` not run: about 13 minutes an outfit, and the paths it drives drape to the same bits above.
    Offered to the user.*
- *Tests: all unchanged in count and passing (`Dforce.*` 62, `Collider.*` 7, `RetainedFuzz` 1, the rest 1,195 and 4
  skipped, bsdf 109).*

*Several dressed figures, measured 2026-11-06 at the user's ask (`scripts/physics-gate/live_figures.py`; the fix renderer 0ec14f1).*
- *Found first: two figures' cloth lost the device. Every simulation submits to the one compute queue from the pool thread
  its frame runs on, with no lock, and Vulkan has a queue used by one thread at a time; one figure never overlaps itself,
  so it never showed. The second figure's first settle beside the first's live steps: a GPU write to address 0, a 2.6 s
  frame, the device lost. Settle mode was exposed too (two figures settling at once). Fixed: `submitAndWait` takes the
  submit alone under a lock, not the wait, so a second figure's frame still queues behind the first's. Bench bits
  unchanged.*
- *10TEST's figure walking (the clip), copies of her in the same outfit beside her, either standing or swaying (a pose
  over the protocol about 25 times a second: the app plays one clip at a time). Headless at 1280x720, its stream read, a
  wide camera on all three, 6 s a window:*

  | | the app | cloth steps a second, each moving figure | a step (its longest) | host update |
  |---|---|---|---|---|
  | 1 walking | 53.8 fps | 32 | 26 ms (49) | 4.8 ms |
  | 1 walking, 1 standing | 53.9 | 32 | 26 (47) | 5.1 |
  | 1 walking, 2 standing | 54.8 | 31 | 28 (54) | 5.0 |
  | 1 walking, 1 swaying | 53.3 | 25 | 36 (134) | 7.4 |
  | 1 walking, 2 swaying | 52.9 | 18 | 51 (147) | 8.2 |
  | light cloth: 1 walking, 2 swaying | 50.6 | 35 | 19 (38) | 9.9 |
  | cloth off: 1 walking, 2 swaying | 53.1 | | | 3.2 |

  *A standing figure's cloth costs nothing once at rest. Moving ones share the compute queue, so each steps less often
  (a step's GPU frame stays about 20 ms); the app's frame rate holds, since the steps are on the pool and the queue. Light
  cloth keeps 35 steps a second on all three and costs the app thread about 2 ms a frame more (three drapes written). GPU
  memory 2.8 to 4.2 GB, none spilled; the renderer's own GPU frame 4.5 to 7.2 ms, the same with cloth off: the scene.*

### 16. VaM Timeline clips. Moderate. Next free protocol. Any time after 4 and 6.
- **Reading:** the `.var` reader and Timeline's keys.
- **Mapping control points:**
  - hip and pelvis onto the hip body;
  - chest, head, hands, knees and feet onto pins, through `parseBone`;
  - toes onto the toe channels, posed kinematically, since there are no toe bodies.
- **Mapping settings:**
  - `hold`/`link` Spring and Damper onto Pins, and `jointDrive` (X, Y and Z targets) onto the Joint drive;
  - springs and dampers keep VaM's natural frequency and damping ratio on our masses: k_ours = k_vam·m_ours/m_vam, c_ours =
    c_vam·m_ours/m_vam, from each controller's own mass;
  - rotation values are torques, at 1 N·m = 10⁷ dyne·cm;
  - a damper with no spring (`jointDriveSpring` 0) is a velocity-level joint damper;
  - MaxForce onto the λ clamp; `comply` has none;
  - Unity's left-handed metres converted;
  - two characters placed relative to each other.
- **Clock:** it runs on the fixed clock.
- **Limits:** Genesis 2's proportions differ, so contact points between characters will be off. The inspected scene writes every
  controller's settings, so nothing is tuned by eye unless another scene leaves them out.
- **References:** Timeline's source is open (`AtomAnimationSerializer`, `BezierAnimationCurve`). A key's letter is `'A'` plus 1 when
  a value follows and plus 2 when a curve type does: `A` a time alone, `B` time and value, `C` time and curve, `D` all three. What a
  key leaves out is the previous key's.
- **Tests:** `VaM.aTimelineClipDecodesItsKeys`, `.aUnityPoseConvertsToTheFiguresSpace`, `.aSpringKeepsItsFrequencyOnOurMasses`,
  `.aDamperOnlyDriveDampsWithoutPulling`.
- **Look at:** the inspected scene's first clip on two G9 figures.
- **First slice, built 2026-11-04 (protocol 28):** one Person's clip on the selected figure, `figure/physics/vam/` and
  `src/fv_host_vam.cpp`. What the inspected scene showed:
  - Timeline's positions are local to the Person's main `control`, which the clip's Pose places. A controller that is Off sits
    exactly on its bone (0.00 cm, 0.00°), so a controller's rotation is its bone's world turn, and Genesis 2 rests in a T-pose along
    the Person's axes. Ours rest in an A-pose, so each limb's target is taken from its bone pointing VaM's rest way.
  - ANIMATION A opens with its root 44 cm under the floor (a kneel): the root's height is kept, the floor under it is our root.
  - Jumped to at once, a kneeling clip folds a standing figure's leg the wrong way and keeps it: 44 cm and 154° off at the left
    foot. A clip that begins blends in over 2 s from where the body is, as VaM starts from the Pose the clip opens on.
  - VaM's joint drives on our masses fight the pins: per controller's mass, the hands end 21 cm off; on the whole body's, 9. VaM's
    masses are its own (a 1 kg hand, a 0.6 kg upper arm). Off by default (`vam::Player::Options`); the clip holds the body at a
    Hold of 0.3 of its own instead, which leaves the Pose tab's setting alone.
  - Measured on Genesis 9 (`VaM.theInspectedClipOnGenesis9`, with `DAZ_LIBRARY` and `VAM_SCENE` set), ANIMATION A after the
    blend: hands 1.6 cm and 4° from their targets, knees 0.9 and 1.5 cm, feet 2.0 and 9.7 cm, head 0.4 cm. VaM's own body is 1.4 to
    3.7 cm from the same targets in the scene's Pose. About 1 ms of CPU a frame.
  - Off where our ragdoll can't follow: INTRO crosses the left leg over the right (its foot 40 cm off), ANIMATION C bends the head
    past the spine's limits (70° off).
  - The solver's pin solve restarts λ each of its two iterations, so a soft pin swings at √2 its frequency (63.1 rad/s for 44.7):
    the conversion keeps VaM's frequency, the solver doesn't yet. `VaM.aSpringKeepsItsFrequencyOnOurMasses` reports it as skipped.
  - Left out: FloatParams, triggers and audio; other atoms; clip sequencing and transitions; the second character and placing two;
    VaM's looks, plugins and dependencies; Comply, ParentLink and PhysicsLink states (Comply plays as On); the toes; VaM's joint-drive
    targets; the clip in the scene file.

### 17. Rain on the skin. Moderate. Protocol 51. Built 2026-11-08, awaiting a look.

Asked for after DripSim, a Skyrim mod: rain lands on the skin, the drops merge into beads, the heavy ones run down the way gravity
pulls in the pose, and the skin dries once it stops. Physics tab › Rain (Amount, Rained for, Dried for, New drops).

- **What runs:** `figure/physics/rain/rain_sim.*`, a pure function of the posed cage, which way is down, the settings and a seed.
  Drops land by rays from a disc across the rain around the body, tilted by gusts up to 35°, so the front and back get some;
  a bead is a cap at 70° whose volume gives its size; it runs once its contact radius² times the slope's sine passes (1.6 mm)² (a
  wet track pins at 0.6 of that, so later runs follow earlier ones); a run follows the smooth normals' slope, wanders by a noise,
  goes along a crease where both sides fall to it, leaves a film, a small bead every 4-12 mm of dry skin, and swallows what it
  meets; what hangs face down falls off once heavy; after the rain, beads dry by 0.022 mm of radius a second, tracks in 25 s.
  Every number is set by eye.
- **When:** `Rain` (`rain.*`) replays it from a dry skin on the pool once the pose, shape, placement or settings stop for
  250 ms, so a still converges and a scene file opens with the same drops. While a clip plays no pass runs: the drops ride the
  skin (they lie in its UVs) and run again for the pose it stops at.
- **Drawn as:** FV water (the renderer's `docs/developer.md`): per material, domes in UV and a damp, a clear coat over the skin.
- **Measured** on Genesis 9 at rest, amount 0.6 for 30 s: 1,599 drops landed, 2,467 beads and 2,791 stretches of track from 77
  runs; the pass about 32 ms on the pool; the table 5,258 domes, 1.1 MB, at most 12 in a cell, packed in 0.9 ms.
- **Left out:** runs during a clip (a step per frame instead of the replay); clothes, hair and a roof keeping rain off the skin
  (only the body shields itself); water on clothes and hair, and drops from hair onto the skin; a dome bending what is under it
  (it only reflects); wind from one side.

## dForce migration and retirement

Cloth is moved, not rewritten:
- the particle core comes out of `solver.cpp` in step 7, so step 12 points `ClothSim` at code that cloth already runs on;
- the driver's tests use the `ClothBackend` fakes (`tests/figure/test_dforce.cpp:1587-1652`), so they hold by construction;
- the solver tests and `fv_parity` are the real gate.

**Mapping, one to one:**

| dForce | Unified |
|---|---|
| `SettleMesh` (`solver.hpp:42`) | `cloth::Surface`, the same struct (step 12) |
| `ClothModel::build` (`solver.cpp:593-894`) | `cloth::build` → Distance, Attach, TriangleSets |
| `EdgeKind` stretch, shear, bend, reach | Distance kinds; reach is pull-only, in the length group |
| buckling | `Distance.buckle` |
| the tether (`solver.cpp:32-38`) | Attach with no maximum |
| `kinematicVerts`, `sweepAt` (`solver.hpp:169`) | inverse mass 0 + the island's kinematic source |
| `collide`, `holdContacts`, `separateStart`, `recoverLost` (`solver.cpp:1368, 1226, 1006, 1110`) | `collide/` rules and utilities |
| `frame`, `settle` (`:1572, :1742`) | `physics::step`, `physics::settle` |
| `partitionEdges` (`:562`) | blocks fixed at build (step 7) |
| `Dforce` modes and scheduling | `physics::Cloth` on `StillPass` + the scene step; Live CPU kept |
| GPU edge colouring (`fv_dforce_gpu.cpp:214`), kernels (`dforce_cloth.comp.slang`) | colours per cluster, `kernels/*.h.slang` + `physics_step.comp.slang` |
| strands' follow-the-leader | leader Distance rows, built in `hair/` (step 14) |
| `fv_parity`'s dForce step (`fv_parity.cpp:239-245, 629-630, 984`) | the same step over Distance rows and `cloth::Surface` (step 12) |

**Gates:**
- **G0 (step 7): the fixed partition.**
  - The noise floor comes first: today's solver, pool of 1 against N.
  - All 52 enabled `Dforce.*` and 21 `DforceStrands.*` tests pass with their bodies unchanged.
  - `Physics.theStepDoesNotDependOnTheThreadCount` passes.
  - On the `fv_parity` dForce cases, the hem, stretch p99 and inside count, and the `dforce-compare.py` bars, move by no more than
    the noise floor. The causes are the partition alone, since λ stays double.
  - CPU settle time is no more than 1.1× the pre-G0 build's, on the same machine.
  - The result becomes the new baseline.
- **G1 (step 12): CPU parity against the G0 baseline,** measured with the ported `fv_parity`, once it has reproduced the old
  tool's numbers on the G0 build.
  - The G0 tests, plus `FvHostWardrobe.HairLeftStandingOutFallsWhenItGoesOn…` (`tests/test_fv_host.cpp:905`) and the vitest
    `sceneFile` and `wornSurfaces` tests.
  - SITB skirt and Kai Dress: 0 inside the body, stretch p99 within 0.01, hem within 0.3 cm.
  - CPU settle time no more than 1.1× the G0 build's, on the same machine.
  - The `scripts/dforce-compare.py` bars (`:229-272`): the drape follows by at least 0.1 cm, its size stays within 0.8-1.25, and
    turned over it rises at least 0.5 cm.
- **G2 (step 13b): the GPU against the CPU reference.**
  - SITB in the A-pose: 0.11 cm mean / 1.1 cm max or better (`improvements.md:798`).
  - Kai Dress standing: hem 16 ± 1 cm, top y 139 ± 1, 0 inside; SITB skirt p99 1.07 or less, 0 inside (`:653`).
  - The hem-by-strength table within 1 cm (`:652`).
  - The `dforce-compare.py` bars.
  - Re-baselined in 13c when cloth's body changes.
- **G3 (steps 13b and 13c): cost.**
  - A dress settle takes no more than 0.78 s of GPU work (`:651`).
  - **Wall time:** the Kai Dress drape is ready within 1.5 s at 30 fps (1.24 s today, `:651`).
  - No app-thread wait over 2 ms, and no `submitAndWait` in physics code.
  - No GPU frame over the budget plus 5 ms, a jump frame included.
  - Live cloth costs 3 ms of GPU or less per dressed figure per frame (a target).
  - Asleep: 0 dispatches.
- **G4 (steps 13b-15): the driver's behaviour against the new backend.**
  - The 400 ms debounce and dropping a stale generation (`ACancelledSettleEndsWithinAFrame`).
  - The clip hold and gravity (`aSlowTurnAddsUpAndATurnDuringAClipWaitsForItsEnd`).
  - The CPU fallback (`aSettleTheGpuCouldNotFinishGoesToTheCpu`), and the restore's fallback to Live on the CPU.
  - The not-a-number and over-range stop (new: `Physics.aBadStepStopsTheIslandAndShowsNothing`).
  - **`Dforce.*` bodies that change, each with its step and reason:**
    - `aSettleOnTheGpuGoesInSlicesAndAnEditDropsItAtOnce` (13b): `settleSome`'s 50 ms slices become the in-frame budget. Restated
      as "a settle goes in budgeted frames and an edit drops it at once".
    - `aFrameTakesTheTimeItIsGivenAndGravityCanTurn`, `aLiveStepKeepsTheClockAtAnyFrameRate`,
      `aTurnOnAFrameTooShortToStepIsStillTaken` (13c): restated for whole substeps with carry, when live cloth goes onto the
      island clock.
  - **Unchanged:** the tests that set Live (`liveModeDrapesThenStepsOnlyWhileSomethingMoves`,
    `aLiveBoneMoveKeepsTheFiguresCentimetres`, `aLiveSimulationAtRestFallsTheNewWayWhenTheFigureIsTurned`), because Live CPU
    stays. Also the tests that set Live GPU through the fake backend, apart from the clock tests above.
- **G5 (step 15): retirement.**
  - An unchanged wire surface: `dforce.*`, `wardrobe.cloth`, `dforce/<prop>`, the scene's `dforce`, `dforceMode` and
    `worn[].cloth`, the `dforce:<mesh>` channels, and `features.dforceGpu`.
  - No include of `dforce/solver.hpp` or `fv_dforce_gpu.hpp` remains.
  - `dforce-compare.py` runs its modes against the new build.
- **Not gates:** DAZ Studio parity (never measured) and the open defects (`improvements.md:537-544`), which are carried over as
  known.

The gates are numbers the user can't check by eye, so their runs are allowed without asking (`CLAUDE.md:20-22`). A run of more
than a few minutes is offered first (`:23-24`).

## Costs, estimated

**At run time:**

| | Where | Estimate |
|---|---|---|
| Contact pass | app thread / pool | snapshot under 2 ms (pointers, matrices, a sparse subtraction), pool under 40 ms (targets); once per stop; nothing written when the result matches. Measured in step 1 against the collider's prepare and apply |
| A contact write's knock-on | app thread / pool | one collider pass (18 ms today) and, with dForce on, one settle, each only when the dent changed |
| A DAZ clip's write-back on a dressed G9 | app thread | never measured; step 2 measures it first. Its parts: a bone drag's `driver.run` 0.18 ms (`improvements.md:581`); a dial frame's host update 1.9 ms (`driver.run` 1.0 with its 0.5 ms flush) and vertex sync 0.8 ms, the body's whole cage going up (`:271-276`). 1-3 ms *est.* |
| Ragdoll step, 20-26 bodies, h 1/600 s | app thread | 0.2-0.5 ms *est.* at 30 fps |
| Gravity feed-forward | app thread | one pass over the bodies a frame, under 0.05 ms *est.* |
| GPU while moving (skin, refine, refit) | GPU | about 9 ms with a heavy hair, measured (`scene-memory-plan.md:33`); the largest cost whatever the solver |
| Flesh on the CPU, 10-15k particles at 1/480 s | priority lane + app thread | 1-4 ms a frame *est.*, plus the timeline interpolation (under 1 ms) and the screw re-skin on a fast turn (up to several ms); step 8 measures it, with a settle running |
| CPU skin of the lobes (8 influences + DQ) | pool | 0.5-1 ms *est.*, once a frame |
| Displacement upload from the CPU | bus | 302 KB a frame per body |
| Moving contact's crossfade | app thread | about a dial step (2.7 ms) a frame for 8 frames, once per stop |
| Live cloth, cluster solve | GPU | 1.5-3 ms a frame per dressed figure, a target to test (15-25 dispatches against 100-150 a substep, at today's 16-25 ms); 13a measures time, barrier phases and parity before the rest is built |
| Settle inside the frame | GPU | 0.78 s of work or less, in up to 25 ms a frame while all else is still; drape within 1.5 s |
| Bake on sleep (live cloth) | app thread | about a dial step (1.9 ms + 0.8 ms sync), once |
| GPU memory | GPU | posed cage 302 KB and displacement 302 KB per body; model and state 5-15 MB per dressed figure *est.* |
| Asleep | — | 0: no step, no write, no dispatch |

**Difficulty** (what makes each step hard is in its heading above):

| Step | Difficulty | What makes it so |
|---|---|---|
| 1 | Hard | the first core pieces, and passes that now poke one another |
| 2 | Hardest | joint limits near the gimbal, gravity compensation, a physical layer under every pose input |
| 3 | Moderate | two bodies sharing an overlap |
| 4 | Easy | the clip already writes the targets |
| 5 | Easy | two drive-sprung bodies |
| 6 | Moderate | two figures in one solve |
| 7 | Moderate | measured against the noise floor |
| 8 | Hard | a new renderer stage; the CPU skin must match the GPU's exactly |
| 9 | Moderate | a gather through the existing binding |
| 10 | Moderate | the limb filter decides what may touch |
| 11 | Hard | the moving and the still model must agree, so nothing pops at rest |
| 12 | Hard | parity with chaotic drapes |
| 13a | Moderate | measuring; the plan's turning point |
| 13b | Hardest | GPU work inside the frame, with a history of lost devices |
| 13c | Hardest | live cloth on a moving body, parity re-baselined |
| 13d | Hard | self-collision on the GPU |
| 13e | Moderate | only if needed |
| 14 | Moderate | follow-the-leader as a core constraint kind, under the same tests |
| 15 | Easy | deletions behind gates already passed |
| 16 | Moderate | decoding the format, converting units and axes |

**Critical paths.** Work goes in sequence, one item at a time, so these are dependency chains, not parallel tracks:
- **To the first look:** step 1.
- **To physics posing:** 1 → 2.
- **To dForce retired:** 1 → 2 → 7 → 12 → 13a → 13b → 13c → 13d → 14 → 15. Step 13a is the decision point.
- **Nothing new to see:** the longest such stretch is steps 7 and 12 together.

## Tests
- **gtest in `fv_figure`, no GPU:** `Physics.*`, `Contact.*`, `Ragdoll.*`, `Soft.*`, `VaM.*`, and `Dforce.*` against the new
  backend.
  - New files are added to `tests/CMakeLists.txt:57-88`, and `src/fv_host_physics.cpp` to the host list at `:196-206`.
  - `NVSHADERS_DIR` reaches them through `fv_figure`'s PUBLIC include.
- **`tests/figure/physics_rigs.hpp`:** a welded sphere, a U-mesh, an inline chain rig and a G8-style bend-twist pair. These
  helpers are file-local today.
- **The shared kernels** are tested as C++, so each GPU projection has a CPU reference.
- **The CPU lobe skin** is tested against `tests/common/skin_reference.hpp`, the GPU skin's float reference.
- **Determinism:**
  - bit-for-bit steps at any thread count, on one machine;
  - whole substeps with carry;
  - merged islands independent of figure order.
- **`FakeGpuBackend`** (`tests/test_retained_deform.cpp`, `test_retained_residency.cpp`):
  - the displacement stage's order: skin, then add, then levels, out of place; and after the plain skin on an unrefined mesh;
  - with an awake GPU island and a still pose: neither early return (`scene_residency.cpp:2751`, `:3044`) is taken. Once asleep,
    they are;
  - the order of the physics dispatches.
- **Host tests** over `HostRig`:
  - one `driver.run` per figure per frame;
  - an asleep figure makes no `setMany`, no `setLocal` and no `SceneChanges`;
  - a contact write pokes the collider and dForce once, and nothing loops;
  - prop moves through every path poke contact;
  - topics, the scene file (missing blocks), undo of leaving Physics.
- **vitest** for each scene-file block.
- **The frame loop** (sleep reaching the still, the cost of the physics phase, GPU parity) needs one real GPU run per step, read
  off `[fv-time]`. It is timing and numbers, so it is allowed without asking.

## Risks
- **Euler-box limits near the gimbal.** The regularised band bounds the corrections, but within it the fold's clamp can still cut
  a little. `aShoulderSweptThroughNinetyGivesSteadyChannels` and `aFormulaDrivenChannelKeepsItsBox` pin it.
- **A formula's driven value changes after the write-back,** so the box uses last frame's driven. A large formula step could still
  let the fold clamp cut a little.
- **Gravity compensation depends on the masses.** A capsule fit that is off shifts the feed-forward, and a held pose drifts by α_j
  times the error. The A-pose test at Hold 0.8 catches it.
- **A ragdoll doesn't balance.** Physics mode holds the hip by default, and the motors hold the pose.
- **The write-back's JCM cage flush grows with the number of figures in Physics.** If step 2 measures over about 5 ms of CPU for a
  clip on a dressed G9, the body cage's sparse upload (`improvements.md:279-280`) comes first.
- **The CPU skin must match the GPU's,** or the displacement shows a seam. A test against the GPU reference pins it.
- **The hold on the formulas.** A queued command that reads formula results before the hold closes reads stale ones. Those calls
  run the pending update at once, and the `driver.run` count test watches the cost.
- **The pool is shared.** Frame physics takes the front of the queue, but helpers already busy on a settle's chunks finish those
  first. Step 8 measures it.
- **Cluster-solve parity.** A different solve order changes the effective stiffness and shifts hems. Crossing constraints keep
  today's sweep count, 13a measures parity before the bulk is built, and G2 catches the rest.
- **In-frame GPU work risks a device reset.** The repo has a history of these (a 530 ms jump frame today). The cost model sizes
  the first frames, timestamps correct the rest, and the step is validated under the crash trail.
- **A jittering fold keeps an island awake** (`improvements.md:542`). The forced sleep after `hold` caps it.
- **Props are messy** (open, doubled or inner faces). The design's fallbacks stand: parity only on closed islands, and an
  ambiguous vertex is left alone.
- **BVHs are only refit while moving,** which traces slower. The bake through `syncVertices` rebuilds a far-moved BLAS before the
  still.
- **Colliders a frame late:**
  - riding props read entity worlds (`FvHost::Impl::boneOffset`, `fv_host_props.cpp:276-287`), so they trail physics-moved bones
    by a frame;
  - animated glTF props move after `onUpdate` (`src/renderer_scene.cpp:366-384`), so as colliders they are a frame late.
- **Shared `.h.slang` restricts the CPU code** to a Slang-compatible subset with no swizzles. A projection that can't be written
  that way keeps a C++ twin with a parity test.
- **Drapes are chaotic.** Bit-level changes can move folds by centimetres with correct code. G0 is set against the measured noise
  floor, not a guess.
- **Unverified facts need the user's library:** the limit figures, which axes are clamped, pectorals as the only soft-tissue
  bones, G8's locked bend twist, and G9's formula-driven twist leaves.
- **The scope is large.** Every step stands alone, so the work can stop after any of them.

## Decisions taken
Taken on 2026-11-04 at the recommended option, apart from 12. Each can be revisited.
1. **Order:** contact dents first, then the ragdoll.
2. **The physical pose** lives in a physical layer in PoseRig, with `Axis::value` as the target. Not: channels written directly
   with the target kept apart, which would reroute five host inputs.
3. **Physics-mode defaults:** the hip held, Hold 0.8 and gravity on, with gravity compensation, so the pose holds exactly and Hold
   sets only how far a push moves a part.
4. **A released pull** stays where it is, as one history step.
5. **Joint limits:** the exact DAZ Euler box with true gradients, regularised in a small band at the gimbal. Not: fitted cones,
   which the fold's clamp can then cut.
6. **Jiggle at rest** decays to DAZ's shape, with nothing baked.
7. **The frame's acceleration in gravity** (a figure carried by the gizmo jiggles) is off at first, for parity.
8. **Live cloth** runs in Physics mode, and on a clip only when turned on. Settle behaves as today.
9. **Names on the wire stay:** `dforce.*`, `dforce:<mesh>`, the scene fields and `features.dforceGpu`. They name DAZ's content,
   not our solver.
10. **Parity target:** today's dForce numbers, not DAZ Studio's.
11. **Self-collision:** the CPU's vertex-face rule at retirement, and edge-edge contacts after.
12. **Strand hair is on the core:** its follow-the-leader step becomes leader Distance rows, with no solver of its own (step 14).
    The planning run recommended keeping strands' own solver as an exception; one system was asked for, so it isn't.
13. **Flesh** runs on a subdivided body only until step 9, then at any subdivision through the plain-skin site.
14. **Over the GPU budget,** the drape is held, and substeps are never cut.
15. **Contact defaults:** on for figures added from now on; a scene file with no contact block opens with it off; the Shape tab is
    its home.
16. **If spike 13a fails,** today's per-colour kernels are ported onto the shared kernels and the unified model. That keeps one
    solver, with two GPU schedules and the 0.78 s settle. Not: retiring GPU cloth, which would leave a CPU settle of about 11.5 s
    on the Kai Dress.
17. **Rigged DAZ props** are colliders only, with no dent and no ragdoll.

## Not doing, and why
- **Jolt, PhysX or any third-party engine:** the user's choice.
- **dForce kept beside the new solver:** one system was asked for. It is retired after G0-G5.
- **Cloth or flesh pushing bones,** or two-way coupling between kinds: one-way coupling keeps one step simple, and cloth never did
  it.
- **Physics on its own thread:** it would add a frame of lag.
- **A ragdoll on the GPU:** its result has to land in PoseRig, so it would need a readback and a frame of lag.
- **Per-frame mesh results through the morph set:** every frame would re-upload whole cages.
- **Float atomics in the solves:** results would stop being deterministic.
- **Bit-equal steps across machines:** it would need our own transcendental functions and `_set_FMA3_enable(0)`, and nothing needs
  it yet.
- **Moving `Collider` and `Dforce` onto `StillPass` as a step of their own:** it is a refactor with nothing to see. They move when
  next touched.
- **Finite-element tissue:** the bulge control stands in for tissue depth.
- **Soft props:** a cushion that gives needs morph channels on prop meshes, which props don't have (the contact design).
- **VaM's soft-body settings, plugins and hair physics:** none of them carry over to Genesis 8/9.

**Later, from the contact design, not in these steps:**
- clothing that presses the body (a tight waistband denting the flesh), which needs ordering against the clothing collider;
- the hand pushed out of jeans between body and collider;
- Softie's extras (Normal/Away, noise), only if the look asks.
