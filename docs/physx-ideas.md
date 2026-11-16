# Ideas from NVIDIA's PhysX repository

Things worth investigating, and possibly adding, from
[NVIDIA-Omniverse/PhysX](https://github.com/NVIDIA-Omniverse/PhysX): the PhysX SDK (5.13 at the time
of reading), Blast (fracture) and Flow (fire and smoke). Found on 2026-11-15 by reading the
repository's README, the SDK changelog, its source layout, Flow's documentation, the tet maker's
header and the signed-distance builder (`GuSDF.cpp`), against our physics core
(`native/vk_gltf_renderer/figure/physics/`), [physics-plan.md](physics-plan.md) and the ledger.

**Nothing here is measured, and nothing is built.** Each entry says what was read and what was not,
and names the first check. An entry taken up moves to [improvements.md](improvements.md).

**The frame for all of it:** the physics plan rules out a third-party engine for the figure ("our
own XPBD solver, with no third-party engine"). That stands. For ragdoll, flesh, dents, cloth and
strand hair our core fits the app better than PhysX would (the comparison is at the end). What PhysX
has that we lack is the *world*: props that move, swept shapes, fire and smoke. So the entries are
algorithms to port onto our core, or stand-alone libraries beside it, never a replacement.

**License:** the SDK's changelog says its source is Apache 2.0 since 5.11; the repository's
`LICENSE.md` is BSD-3-Clause and names no directory. Either way ported code keeps NVIDIA's notice.
No license was found stated for Flow or Blast on the pages read: check each directory before copying
from it.

Difficulty: **Easy**, **Moderate**, **Hard** or **Hardest**, each with what makes it so. Our paths
are relative to `native/vk_gltf_renderer/`. PhysX paths are relative to the repository root.

---

## Ranked picks

Ordered by what they give for the work.

1. **The walker and the ship meet the scene as shapes, not rays** (Moderate). Fixes two limits the
   ledger lists for Play mode.
2. **Inside and outside of a messy prop, by winding number** (Moderate). The plan's standing risk
   "props are messy" has a known answer.
3. **Record the app's own cloth steps and replay them** (Moderate). The open Live clipping does not
   reproduce in our harness; this is the tool that would make it.
4. **A cushion that gives** (Hard). The most visible missing thing in a seated scene.
5. **Fire and smoke** (Hardest). The one large new capability.
6. **Props that fall and get knocked over** (Hard). Only if moving props are wanted.

Smaller, or only on request: closed shells for collision copies, mass splitting where contacts
pile up, structures that break, water that pours.

---

## The entries

### The walker and the ship meet the scene as shapes, not rays — Moderate

- **What:** PhysX's character controller sweeps a capsule through the scene and slides it along what
  it meets, with a step height and a slope limit
  (`physx/source/physxcharacterkinematic/src`: `CctCharacterController.cpp`, `CctSweptCapsule.cpp`,
  `CctSweptVolume.cpp`). The same sweep serves a flying body.
- **Where it pays:** Play mode's listed limits (improvements.md, *Open: library, installer,
  features*): "the ship meets things through rays from its centre and its far points (a wing's edge
  between them can clip a corner, and a turn isn't swept)", and the walker's rays (a thin part can
  slip between them). Stairs in the derelict structures want the step height.
- **What we have:** `src/fv_play.*` (the controllers, pure and unit tested), rays against props,
  places and the backdrop's trees (their trunks as columns) and stones, at three heights round the
  walker and from the ship's centre, nose, tail and wingtips (11-15); the
  core's `TriangleSet` with its `SurfaceIndex` per prop (`figure/physics/collide/`), which already
  answers closest-point queries in the prop's own space.
- **How:** port the sweep-and-slide loop onto our own triangle sets: a capsule against triangles
  along a move, the earliest hit, the remainder projected along the hit plane, a few rounds. The
  ship takes a capsule or two (fuselage, wings). No PhysX code is linked.
- **Difficulty:** Moderate. A swept capsule against triangles is new geometry code for us; the
  loop's corner cases (wedges, steps, ceilings) are where the controller's years went.
- **Not read:** the controller's source itself, only its file list. Read it before designing.
- **Check:** unit tests in `tests/test_fv_play.cpp` (a thin rail stops the walker; a wall stops a
  wingtip; a 20 cm step is climbed and a 60 cm one is not). The user walks a derelict place.

### Inside and outside of a messy prop, by winding number — Moderate

- **What:** PhysX builds a signed distance field from a triangle mesh by winding numbers
  (`physx/source/geomutils/src/GuSDF.cpp`: `Gu::computeWindingNumber`, inside above 0.5,
  `SDFUsingWindingNumbers`). It repairs what it can first (`analyzeAndFixMesh`: duplicate vertices
  and triangles, orientation), closes holes in an open mesh (`fixSdfForNonClosedGeometry`), and has
  a sparse form that keeps fine cells only near the surface (`SDFUsingWindingNumbersSparse`). It is
  plain C++ on the CPU.
- **Where it pays:** the plan's risk "Props are messy (open, doubled or inner faces)", whose
  fallback today is ray parity on closed islands only, with an ambiguous vertex left alone. The
  user's furniture is DAZ props (8TEST's chair), which are often open shells. Contact dents, the
  ragdoll against props, the soft flesh's touch and cloth against furniture all ask the same
  question.
- **What we have:** `physics::DistanceField` (`figure/physics/collide/distance_field.hpp`, strand
  hair's), closed-island flags on `TriangleSet`, the `pushOut` rule.
- **How:** two sizes. Small: the winding number alone as the inside test where parity can't be
  used, keeping our closest-point queries. Large: a sparse field per static prop, built once on the
  pool and cached with the prop, so every consumer reads distance and side in one lookup.
- **Difficulty:** Moderate for the small one (a winding number over a BVH with far clusters summed
  as one), Hard for the field (memory per prop, the cache, every consumer moved).
- **Check first:** count, on the user's library environments and 8TEST, how many props near a
  figure have open islands, and how many contact vertices today's rule leaves alone. If few, drop
  it.

### Record the app's own cloth steps and replay them — Moderate

- **What:** PhysX ships a recorder (OmniPVD) that writes every step's objects to a file for a
  debugger to scrub through. The idea, not the code.
- **Where it pays:** the open Live cloth failure (cuffs through the hands, the thigh through the
  dress). Our walk harness does not reproduce what the user sees, so fixes were promised from
  numbers that did not hold. The recorded finding was that the failure lies in what the walk doesn't
  model: the GPU solver or what is drawn between steps.
- **What we have:** cloth job files (`figure/physics/cloth/job.hpp`, read by `fv_parity` and
  `fv_cloth_bench`), written by tests only; the bench's `--trace`.
- **How:** an env switch in the host writes each Live step as it ran in the app: the job, the pose
  at launch and at landing, the drape that landed, and what was drawn each frame between. The bench
  replays it and counts inside-the-drawn-body per drawn frame, not per step.
- **Difficulty:** Moderate. The file format exists; the drawn-frame capture and its replay are new.
- **Check:** a recording of 10TEST's walk with the Witch Dress shows the cuffs and thigh in its
  counts. If it does, every later fix has a number that matches the eye.

### A cushion that gives — Hard

- **What:** PhysX's soft bodies don't simulate the drawn mesh. They fill its volume with a coarse
  grid of tetrahedra (`PxTetMaker::createVoxelTetrahedronMesh`,
  `createRelaxedVoxelTetrahedralMesh`, in `physx/include/extensions/PxTetMakerExt.h`), simulate
  that, and carry the drawn vertices inside it.
- **Where it pays:** a seated figure dents and the sofa does not. The plan lists "Soft props" under
  *Not doing* because a prop has no morph channels to write a dent to. A coarse cage with the drawn
  mesh carried in it needs none.
- **What we have:** particles, distance and volume constraints, still passes, and a displacement
  added after the skin (`RetainedScene::setMeshDisplacement`), for figures.
- **How:** per soft prop, a voxel cage of particles held to their rest by attachments (softness per
  prop), pressed by the figure in the contact still pass, the drawn vertices moved by their cell.
  The displacement path would have to take a prop's mesh.
- **Difficulty:** Hard. Which props are soft has to come from somewhere (a name rule, a switch in
  the prop's panel); the body and the cushion must share the overlap (the Softness share exists for
  people); displacement on prop meshes is new.
- **Check first:** which of the user's seats are one mesh with the frame (a cage would bend the
  wooden legs too) and which have the cushion as its own island.

### Fire and smoke — Hardest

- **What:** Flow, a real-time fluid simulation on sparse voxel blocks (32x16x16, allocated where the
  emitters and the fluid are, with no bounding box) with a combustion model. Its simulation is HLSL,
  with bytecode for Vulkan and DX12 and a default Vulkan implementation that can share buffers and
  semaphores with a host. It can build NanoVDB grids for export.
- **Where it pays:** a campfire or a burning barrel in a derelict yard, chimney smoke, the ship's
  exhaust, club smoke in 1TEST. Nothing of ours does any of it.
- **What we have:** haze, clouds and mist as analytic media. No volume from data: the entry *VDB
  smoke and fog volumes* in [falcor-ideas.md](falcor-ideas.md) (Hard) was parked because the
  library has no volume files. Flow would be the source of them.
- **How:** two halves. The simulation, on our device or its own with shared buffers. The picture:
  the path tracer tracing a grid (the Falcor entry), with fire as an emitter that lights the scene.
- **Difficulty:** Hardest. Two Hard pieces, plus GPU time taken from the path tracer every frame,
  DLSS-RR on smoke untested, and a volume that changes every frame against the still's
  accumulation.
- **Not read:** Flow's source, its license, and whether it can run on a device it didn't create.
- **Check first:** build Flow's own sample, read the simulation's cost at a campfire's size on the
  4080, and export one frame to NanoVDB. That one frame also tests the Falcor entry.

### Props that fall and get knocked over — Hard

- **What:** PhysX's rigid bodies: convex hulls cooked from a mesh, contact manifolds between
  convex shapes and against triangle meshes, stable stacks.
- **Where it pays:** the yards' clutter (barrels, crates, tyres), a chair a ragdoll falls against, a
  prop dropped onto a table. Today every prop is a static collider; the Drop tool places, it doesn't
  simulate.
- **What we have:** `figure/physics/rigid/world.hpp`: bodies with a capsule each, ball joints, pins,
  a ground plane, static triangle sets. No convex shape, no body that isn't part of a figure.
- **How, two routes:**
  - port: a convex hull per prop, convex against convex and against triangles, into our world, so
    ragdolls and props share one solve;
  - link PhysX's CPU side for props alone, with figures entering it as moving capsules. Quicker, but
    a second engine and a second collision world, which the plan's first rule is against.
- **Difficulty:** Hard either way. Ported, the contact generation is the bulk; linked, the seam
  between two worlds is (who moves whom, a frame's lag, units).
- **Check first:** ask whether moving props are wanted at all. It hasn't been asked for.

### Smaller, or only on request

- **Closed shells for collision copies** (Easy to Moderate). `PxTetMaker::remeshTriangleMesh`
  rebuilds a mesh from a voxel grid and projects it back onto the original;
  `simplifyTriangleMesh` then thins it. Our collision copies (`figure/physics/cloth/coarse.cpp`,
  meshoptimizer) needed 1/32 of the usual error on the Witch outfit's necklace because thin rings
  folded flat, and it stayed at 68k faces. A voxel shell can't fold. Check: that necklace's face
  count and measured error by both routes.
- **Mass splitting where contacts pile up** (read first). PhysX 5.10 "extended per-vertex
  mass-splitting to contacts and attachments between deformable bodies". Our cloth-meets-cloth
  over-corrected when both sides pushed the full cap, fixed by half pushes; a vertex in several
  contacts at once is the general case. Read their rule, compare with ours, build only if a drape
  shows the symptom.
- **Structures that break** (Hard). Blast: fracture authoring, a support graph, a stress solver.
  Only with moving props above, and only if breaking the derelict structures is wanted.
- **Water that pours** (Hardest). PhysX's particle fluid with a surface extracted from it. GPU only,
  in CUDA, so it would be a port. Not asked for.

---

## Not worth taking

Each was looked at; the reason is so it isn't proposed again.

- **Replacing our core with PhysX.** PhysX assumes many bodies with coarse shapes; ours serves one
  very detailed figure. DAZ's Euler-box limits, a body that reshapes every frame as the cloth's
  collider, and quad cloth with shear all cut into its solver and collision code, so "shaping it"
  would mean maintaining a fork far larger than our renderer.
- **Its GPU code.** The deformable bodies and particles are GPU-only and written in CUDA: a second
  GPU context beside the path tracer, or hundreds of kernels ported to Vulkan.
- **Its cloth.** NvCloth is no longer in PhysX 5. Its ideas (ties about the body, a capsule floor)
  were taken on 2026-11-06, and the capsules-only approach measured worse on the user's walk (1,240
  vertices inside against 369). It does not address the open Live clipping, which comes from the
  step rate and the detailed body.
- **Articulations.** Limits are per twist and swing axis, not DAZ's Euler orders, and the docs warn
  that stiff drives against limits may not be stable. Our exact tree solve holds a pose exactly,
  and the user liked it.
- **Finite-element flesh.** The plan rules it out; ours costs 0.23 ms a frame.
- **Hair.** No hair system was found in the current source or changelog.
- **Vehicles.** The ship has no wheels. The car play mode drives since 2026-11-16 is our own raycast vehicle (`fv_play_car.cpp`), a small integrator like the ship's: PhysX's vehicle SDK would have meant its rigid bodies and scene for one body on four rays.

**Not checked:** whether PhysX's GPU runs repeat bit for bit (ours do, and the gates depend on
it); and, with the deformable-surface page down on the day, that its cloth is isotropic triangles
and that a mesh reshaped every frame can't be its collider (both from memory).
