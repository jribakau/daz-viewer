# Physics for figures

Asked for on 2026-11-03/04: a physics-based way to move figures, as Virt-A-Mate does, so that animations made that way can
play here. Two modes to switch between, skeletal animation on top of the physics, and room later for soft bodies and
deformation. This is the plan: what it stands on, the design and the steps. Nothing here is built yet; every cost is an estimate
until a step measures it.

## What is true today

- **A figure is posed bone by bone.** `fv::pose::PoseRig` (`figure/pose/pose_rig.hpp`) holds Euler channels per bone in DAZ's
  rotation order, clamped to the figure's limits. After every change, `afterPose` runs the formulas: JCM correctives, twist bones,
  joint-centre offsets. Conforming clothing follows through followers. `setLocalTransform(bone, q, position)` is the way back from a
  quaternion. It picks the nearer of the two Euler solutions and subtracts what formulas add, but it runs the formulas once per
  call.
- **Bones carry what a ragdoll needs** (`scene/graph.hpp` `JointData`):
  - each bone's centre, end point, orientation and rotation order;
  - real limits: almost every Genesis 8/9 channel is clamped to anatomical ranges (G8 `lShin` x -11..155, G9 `l_forearm` y -135..20,
    `head` x -30..25). The hip is ±180 and the root unclamped.
  - G8 has bend and twist bones in its chains. G9's twist bones are leaves that formulas drive.
  - The only soft-tissue bones are the pectorals: no breast or glute bones.
- **The posed body is available on the CPU.** `dforce::skinLocal` (`figure/dforce/skin.hpp`) skins the morphed cage
  (`MorphSet::morphedCage`) with the cage skin. The collider and dForce both use it.
- **dForce is an XPBD cloth solver** (`figure/dforce/solver.cpp`) on the CPU and the GPU (`src/fv_dforce_gpu.cpp`, `shaders/dforce_cloth.comp.slang`).
  - It has stretch, shear, bend and reach constraints, and a tether to the skinned anchor for vertices with partial strength.
  - It collides with the body's triangles in a 2 cm spatial hash (`TriGrid`).
  - Its modes are Settle, Live and Live on the GPU, and it sleeps when at rest.
  - Its result goes back through the CPU as a hidden morph channel, read back from the GPU first. That path uploads the whole cage
    each time it changes.
- **The GPU deforms in one order** (`src/scene_residency.cpp` `syncDeforms`): morph, then skin (for a subdivided figure, skin the
  cage, then the stencil levels, normals and tangents), then refit the BLAS. A skin reruns only when the joint pose changes.
- **Animation** is a glTF model's clip or a DAZ animation on a figure (`FvHost::Impl::applyFigureAnimation`), one at a time. It
  goes through `PoseRig::setMany`, not the history.
- **While anything moves** the view stays on DLSS and no still refines.
- **No physics library** is anywhere in the tree.

**A Virt-A-Mate scene** (`ispinox.Bachelorette_1_Ext.2.var`, looked at 2026-11-04) is a zip archive.
- **The animation** is in its scene JSON, as AcidBubbles Timeline clips: 21 per character, the main ones 120-125 s.
- **What a clip keys:**
  - about 13 control points per character (hip, pelvis, chest, head, hands, feet, knees, toes), positions and rotations;
  - VaM's own dial names;
  - plugin and material parameters.
- **What the scene records** of each control point is only what differs from VaM's defaults: a hand's `holdPositionSpring` of 3000,
  a knee's `jointDriveXTarget`, the hip's position and rotation off.
- **VaM's physics** moves the rest of the body. In clip A most points have one key; the hands have 223 and 184.
- **VaM's bodies are Genesis 2.**

## The design

**Jolt Physics** (MIT, C++): rigid bodies, joint motors, and soft bodies tied to a skinned mesh, all in one engine.
- **Ragdolls:** `Ragdoll::DriveToPoseUsingMotors` / `DriveToPoseUsingKinematics`.
- **Skinned soft bodies:** `SoftBodySharedSettings::Skinned`, where each vertex may stray a set distance from its skinned place,
  with a back stop that keeps it from sinking in.
- **Where it goes:** fetched at configure time, as cpp-mcp is.
- **Where it runs:** wrapped in a new `figure/physics/`, Vulkan-free like the rest of `fv_figure`, so it unit-tests without a GPU.

**A ragdoll per figure** (`PhysicsRig`), built from the loaded figure:
- **Bodies:** one per main bone, about 20: hip with pelvis, abdomen, chest, neck, head, collars, upper arms, forearms, hands,
  thighs, shins and feet. A G8 bend and twist pair is one body.
- **Shapes:** a capsule along the bone's segment, from its joint to its children and end point (the segment `PoseRig::nearestBone`
  already works out, to be factored out). It is fitted to the cage vertices the bone weights most, on the morphed shape.
- **Mass:** from each capsule's volume.
- **Joints:** at DAZ's joint centres, with per-axis limits taken from the channels, in the bone's orientation frame. A six-degree
  joint keeps a knee's one-way bend. Adjacent bodies don't collide with each other; the rest of the body does (a hand stops at the
  thigh).
- **What stays as it is:** fingers, toes, the face and twist bones keep their channels and formulas.

**Two modes per figure**, Skeletal (today, the default) and Physics:
- **Entering Physics** starts the ragdoll from the current pose, at rest, so nothing jumps.
- **In Physics:**
  - the Pose tab, presets and animations set what the joint motors aim for, the *target pose*;
  - what shows is where physics got: each step's body transforms go back to bone rotations through a batched
    `setLocalTransform` that runs the formulas once.
- **Leaving Physics** keeps the pose physics reached, as ordinary channel values to edit bone by bone.

**Animation on top of the physics** (a powered ragdoll):
- **The motors:** a playing clip sets the target pose each frame, and the motors drive the bodies towards it.
- **Strength**, overall and per body part, goes from following exactly (driven as kinematics, as Skeletal plays it) to loose (only
  gravity and contacts).
- **VaM's control points** become springs that pull a body towards a keyed target, with VaM's hold spring and damper.

**Where it runs:**
- **On the application thread, in `FvHost::onUpdate`**, after the panels' edits and the figure's animation and before the figure
  pump, so input, physics and pose land in the same frame, with no frame of lag.
- **Time:** fixed 60 Hz steps with collision substeps, from the real time since the last frame, clamped as dForce Live is.
- **Rest:** a figure whose bodies have all gone to sleep (Jolt deactivates bodies that stay slow) stops writing its pose, so the
  still refines. A figure in Physics that never rests would hold the view on DLSS for good, so sleeping is part of step 1.

**Interface:**
- **Protocol:** `physics.mode {prop, mode}`, `physics.set` (strength, gravity, pins), and a `physics/<prop>` topic (mode,
  asleep, bodies).
- **The app:** a Physics section in the Pose tab, posing's one home. A pull mode in the viewport: press on the body and drag; the
  point follows on a spring.

## Steps

Each ships alone: a commit and renderer pin, unit tests, and what to look at. **S** = hours, **M** = a day or two, **L** =
multi-day, **XL** = weeks.

1. **Ragdoll, the two modes, rest.** L. Jolt in the build; `figure/physics/` (bodies, joints, limits, filters); the batched write-back;
   the per-frame step and sleep; `physics.mode`; the Physics switch in the Pose tab; a floor at the ground's height; pulling a body
   part with the mouse. *Look at:* switch a Genesis 8 or 9 figure to Physics. It should stand as posed (motors holding), and
   following a pulled hand the arm and torso move within their limits. Let go: it comes to rest and the still refines.
2. **Pins and props.** M.
   - Hands, feet, hip and head can be pinned where they are, as VaM's control points: position and rotation, spring and damper.
   - Model props become static colliders (convex parts of their meshes), so a figure can be settled onto a chair or a bed.
3. **Animation through physics.** M. A figure's animation drives the motors. Strength overall and per body part; parts driven
   exactly. *Look at:* a DAZ animation in Physics mode with loose arms.
4. **VaM Timeline clips.** M-L.
   - **Reading:** a `.var` reader and Timeline's clip format, which is open source: key encodings, curve types, segments and
     layers.
   - **Mapping:** control points onto Genesis 8/9 bodies; VaM's units and axes (Unity is left-handed, metres); VaM's dial names to
     DAZ's where they match.
   - **Two characters:** each placed relative to the other.
   - **Left out:** triggers, sound and plugins.
   - **Limits:** VaM's default springs aren't in the file and are tuned by eye. Genesis 2's proportions differ, so contact points
     between characters will be off.
5. **Secondary motion with bones.** S-M. The pectoral bones on springs, following the chest's acceleration. Cheap, and the only
   soft-tissue bones Genesis has.
6. **Soft-body flesh.** L-XL.
   - **The proxy:** the figure's cage over soft regions, masked from body landmarks as the procedural layers' masks are: chest,
     glutes, belly, thighs.
   - **The simulation:** a soft body whose vertices are tied to their skinned place (a max distance and a back stop).
   - **Its result:** an offset per cage vertex, added on the GPU right after the cage skin and before subdivision (a new
     displacement stage in `refineChains`, with its own dirty flag). It is not a morph channel: that path costs a dial step on every
     frame.
   - **Clothing** that conforms gets the same offsets through the wardrobe's binding to the body surface, or the flesh moves under
     it and pokes through.
   - **The engine:** Jolt's soft bodies first, which collide with the ragdoll for free. If that costs too much on the CPU, dForce's
     GPU kernels (tether, edges, collide) are the second way.
7. **Contact deformation.** L.
   - **Dents:** the soft proxy collides with hands, the other figure's bodies and props, and dents where pressed, within the back
     stop, with a bulge around for volume.
   - **To check:** Jolt's soft bodies collide with rigid bodies; whether two soft bodies collide with each other needs checking
     before this step.
8. **Cloth on the moving body.** M. dForce Live keeps stepping while physics moves the body (today it waits for a clip to stop),
   against the body with its soft offsets.

Steps 1-3 stand on their own as physics posing. Steps 4 and 5-8 are independent of each other.

## Costs, estimated

| | Where | Estimate per figure |
|---|---|---|
| Ragdoll step, ~20 bodies, 60 Hz, 4 substeps | CPU, application thread | under 0.5 ms, 1-3% of an 18-35 ms frame |
| Write-back and formulas | CPU | as a DAZ animation playing: measured when step 1 is |
| Skin, refine, BLAS refit while moving | GPU | as a playing animation or a bone drag (about 9 ms with a heavy hair, `scene-memory-plan.md`) |
| Soft body on a 5-10k vertex proxy | CPU, Jolt's threads | perhaps 1-3 ms: measured before step 6 commits to the CPU |
| Displacement upload | GPU | the proxy's offsets each frame, a few hundred KB |

The frame is GPU-bound, so CPU work runs beside it and shows only if it outgrows the GPU's share. Nothing here adds a frame of
input lag. What costs most is that a moving figure never refines a still, so resting matters more than speed.

## Not doing, and why

- **Running physics on its own thread:** it would add a frame of lag, and the ragdoll is cheap enough not to need it.
- **VaM's own soft-body settings, assets, plugins and hair physics:** none of them carry over to Genesis 8/9.
- **Cloth pushing the body:** dForce collides one way, and stays that way.
- **A second renderer path for physics previews:** the path tracer with DLSS draws it, as everything else.

## Testing

- **gtest on a test rig:** a short chain with weights, written inline as the pose clip tests are. The box figure has too few bones.
  - it holds its pose under gravity with motors and falls without them;
  - limits hold;
  - a pinned or pulled point reaches its target;
  - it sleeps within a set time;
  - entering and leaving Physics moves no bone past a tolerance;
  - the same inputs give the same steps.
- **Host tests:** the mode switch and the topic.
- **Frame-loop behaviour** (sleep reaching the still, the cost per frame) needs a real GPU run, so each step measures its own costs
  once.
