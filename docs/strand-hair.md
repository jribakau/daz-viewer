# Strand hair: how a shipped game does it, and the live-hair experiment

Written 2026-11-22. Two parts: what was learned from the hair shaders of a current open-world console game, and
what was built in Figure Viewer from it (on `fv-native`, behind a switch that is off by default).

## In short

- The game's hair is fast for structural reasons, not because of one clever solver. It simulates a small set
  of guide strands with one non-iterative pass per frame, generates every render strand on the GPU from those
  guides, and bounds each consumer's cost separately: the rasteriser by screen area, the ray-tracing BVH by a
  cut-down copy of the hair.
- Its simulation is the same family as Figure Viewer's settle (follow-the-leader with a velocity correction,
  plus a local shape constraint). The settle was never the slow part here.
- What Figure Viewer lacked was a cheap way to *show* hair that moves: every strand is a ribbon in one large
  BLAS, and rebuilding or refitting that each frame is what costs.
- The experiment adds that: while a hair settles, a share of its strands is drawn wider and traced from a
  small BLAS built anew every frame, then the whole hair is drawn once at the end. It needs no second copy of
  the geometry.

## Where the findings come from

The game's shaders were disassembled (AMD RDNA2 machine code, one text file per shader). About 130 of them
belong to the hair system. They carry no variable names: only the entry-point name and the list of bound
resources survive, so everything below is read from instructions, buffer loads and stores, and constants.

Confidence is marked **H** (read directly from the code), **M** (structural inference) or **L** (a guess).
Nothing here is the game's code; it is a description of what the code does.

## How the game's hair works

### The pipeline, in frame order

1. **Pose.** Skin each simulated strand's rest shape with the character's bones; that is the target the
   simulation pulls toward.
2. **Simulate** the guide strands: one per-vertex pass, then one per-strand pass.
3. **Generate** every render strand from the guides.
4. **Modify**: style blending, cut masks, fire.
5. **Draw**: rasterise strands into a visibility buffer (hardware or compute), then resolve and shade per tile.
6. **Ray tracing**: write a cut-down ribbon mesh for the BVH.

### Simulation (`smh_pose_*`, `smh_sim_*`)

**Data.** Strands have a fixed vertex count per hair (stored in 8 bits), and at most 65,535 simulated strands
(16 bits), so every index is a multiply. Rest shapes are half floats, targets are 16-bit positions inside a
per-hair box, velocities are half floats, parameters are bytes. (**H**)

**Pose passes.** Each strand's rest vertices are skinned by up to 8 bones into two targets: the skinned rest
position, and the same plus an authored offset. A length scale (skinned neighbour distance over rest
distance) is stored with them. (**H**)

**Per-vertex pass** (`SolvePerVertConstraint`). Every vertex is independent and reads only last frame's data:

- Reproject last frame's position and velocity into this frame's space. (**H**)
- Forces: gravity; wind drag using only the component across the strand's tangent, quadratic in speed; a
  second parameter set on one side of a plane, with linear drag and buoyancy, which fits water. (**M**)
- Integrate, with damping applied relative to the character's own motion and a speed clamp. (**H**)
- Pull toward the skinned target: `x += (target - x) / (1 + a*b / dt^2)`, an implicit spring whose compliance
  comes from a per-vertex curve. (**H** for the formula)
- Collide with a list of analytic shapes (capsules, cylinders, boxes, ellipsoids, tapered capsules) already
  in simulation space. A collider either pushes the vertex out or blends it toward the pose. No distance
  field, no ray tracing. (**H** for structure, **M** for the shape names)

There is no length or neighbour constraint in this pass, so it needs no colouring or averaging.

**Per-strand pass** (`SolvePerSplineConstraint`). One thread walks a strand root to tip:

- Each vertex is placed exactly one rest length from the one before it (follow-the-leader), so strands never
  stretch, in a single sweep. (**H**)
- The direction blends in a share of the next segment's direction when that segment is stretched. (**H** for
  the maths, **M** for the intent)
- Velocity is corrected as in Müller et al. 2012, "Fast Simulation of Inextensible Hair and Fur": each
  vertex's position correction is subtracted from its parent's velocity, scaled by
  `saturate(1.165 - 9.9*dt)` times a per-hair byte. (**H**)
- A second version of the pass runs one strand per GPU wave, one lane per vertex, for strands of up to 32
  vertices. (**H**)

**Numbered variants** behave as a 3-bit feature mask (**M**):

| Bit | Adds |
| --- | --- |
| 0 | A bend / local-shape constraint: the pose's next segment, rotated by how the previous segment has turned, is the target; both vertices move toward it |
| 1 | Collisions that also look at the pose, and colliders that can pin a vertex |
| 2 | Follower strands with no state of their own: their previous position and velocity are a 3-way blend of guides |

**Other passes.** `LodBlend` fades the simulation toward the pose by a per-hair byte. `InitSimBuffer` and
`EstimateStartPosition` start a hair from its pose, the second with a sag estimate. (**H**)

No shader has an iteration loop. The time step is a per-dispatch value with a floor of 1/360 s, so any
sub-stepping is done by dispatching again. (**H** for the absence of loops, **L** for sub-stepping)

### Render strands (`smh_gen_*_CS_InterpolateStrands`)

Render strands are not stored. Each is generated on the GPU, one thread per strand:

- **Root.** Hash the strand's number, pick a random triangle of a scalp mesh (up to four tries), reject it if
  its region is hidden or a density map says so, then pick uniform barycentric coordinates. (**H**)
- **Length.** The smaller of an authored length and a length-map value, with random variation. (**M**)
- **Shape.** Each vertex is the barycentric blend of the three guides at the triangle's corners, at the same
  vertex index. Weights are per strand, not per vertex. The step direction follows the simulated guides and
  the step length follows the rest guides, clamped so the strand never exceeds its length. (**H** for the
  blend, **M** for the walk)
- **Extras**, by variant: a single-guide mode, a twist along the strand, frizz noise, a per-hair 8x8x8 volume
  tested at the root (probably burn damage). (**H** to **L**)
- **Output.** 16 bytes a vertex: 16-bit position in the hair's box, half-float arc length, a packed frame
  vector. A strand whose last vertex has no length is culled, and every later pass checks that one flag.
  (**H**)

The 80 variants are a one-hot root-placement mode in the low bits and feature flags above it. (**H** for
mode 1 and 16, **M** or **L** for the others)

Because roots come from a hash, **strand order is random by construction**. Any contiguous range of strands
is an even sample of the hair. Several of the points below depend on that.

### Drawing (`VS_HairStrandGeometry`, `PS_HairStrandVBuffer`, `smh_draw_*`, `hair_resolve_*`)

**Two rasterisers write the same visibility buffer**: one 64-bit value a pixel holding the segment id,
the hair instance and a 24-bit depth in the top bits.

- **Hardware.** An instance is a strand; each point becomes two vertices of a camera-facing ribbon. Width
  comes from a taper table. A strand thinner than a pixel is drawn one pixel wide and kept with probability
  true width over drawn width, using noise that changes per strand and per frame. (**H**)
- **Compute** (`VisHair`). One thread per segment: clip, drop sub-pixel segments in proportion to their
  area, walk samples along the segment, and write with a 64-bit atomic max so the nearest wins. (**H**)

**Resolve.** Hair pixels are classified in 4x8 half-tiles into 8 lists by a 3-bit feature mask, and each list
is shaded by its own shader through an indirect dispatch. Shading refetches the segment's vertices and
writes G-buffer targets, one sample a pixel. A blur runs only on 16-pixel tiles flagged during the resolve.
(**H**)

### Ray-tracing geometry (`bvh_skinning_smh_CSGenerateHairVB`, `...IB`)

This is the part closest to a path tracer's needs:

- A compute shader writes plain `float3` vertices and an index buffer: two vertices a point, two triangles a
  segment. (**H**)
- The ribbon is **flat and not camera-facing**. Its side is the cross product of the tangent and a random
  unit vector per strand. (**H**)
- **Fewer points per strand**: point `j` of the BVH strand reads the nearest source point, with no
  refitting. (**H**)
- **Fewer strands**: the shader takes a contiguous range `[first, first + count)`. With random strand order
  that is an even sample. (**H** for the range, **M** that it is used to cut strands)
- **Width times `1/s`**, where `s` is a per-geometry scale. That `s` is the kept share of strands is an
  inference. (**H** for the formula, **M/L** for the meaning)
- Culled strands collapse to a point, giving degenerate triangles. (**H**)

### Why it scales

- Only guides are simulated, with one pass of each constraint and no iteration. (**H**; that only guides are
  simulated is partly inferred from names)
- Fixed vertex counts and strides: no per-strand offsets anywhere. (**H**)
- Sub-pixel strands are handled statistically (drop or fade, then widen), meant for temporal accumulation.
  (**H**)
- Raster shading cost is bounded by screen area: one sample a pixel, tile lists, indirect dispatch. (**H**)
- Shadows and the BVH each draw their own, coarser copy of the same strands. (**H**)
- Density and width share one factor, so thinning a hair widens what is left. (**H** for the formula, **M**
  for the reading)

### Not determined

- The pass schedule, sub-step count and every LOD choice: all are made on the CPU.
- The exact per-vertex transport in strand generation, and what generation modes 2 and 8 are.
- What each collider type id is geometrically.
- The hair lighting itself and the ray-tracing resolve shaders were not analysed.

## What Figure Viewer had

- Strand hair is polylines over a posed cage, drawn as flat ribbons facing out from the roots' middle,
  expanded on the CPU (`scene::expandStrands`) each time the hair is posed.
- A dForce hair settles on the GPU (`render/strand_settle*`): TressFX local shape constraints, then dynamic
  follow-the-leader, colliding by ray queries against the scene's TLAS. It runs 64 steps a frame for about
  15 frames, out of sight, and only its last frame draws the ribbons and rebuilds the hair's BLAS.
- Hairs grown about a guide are the guide plus a constant offset, not a blend of guides.
- A hair is large: Leyla 9's is 100,757 strands, 2.5 million points and 9.6 million triangles in one BLAS.
  The renderer's own notes record that drawing the hair as it fell, refitting that BLAS each frame, made
  frames ten times slower than the settle itself.
- There is no hair BSDF and no rasterisation path.

So the simulation matched the game's in kind, and the gap was the cost of showing motion.

## The experiment: live hair

**What it does.** While a hair settles, each frame draws only a share of its strands, each as wide as the
strands it stands for, and builds a small BLAS over just those. When the settle ends, the whole hair is drawn
and its own BLAS rebuilt, as before.

**How it stays cheap** (the three ideas taken from the game):

1. **Strand order by level of detail.** `scene::lodPlace(strand)` is a hash of the strand's number in
   `[0, 1)`. The DAZ import now appends each material group's triangles in order of that place
   (`scene::sortByLod`) and says so (`Strands::lodOrdered`). Any share of a hair is then the head of each
   part's triangle list. Each part keeps at least its first strand, so a small group never vanishes.
2. **A BLAS over the head of the lists.** The live BLAS uses the same vertex and index buffers as the full
   one, with a smaller primitive count per geometry. A hit's geometry and primitive index mean the same
   thing in both, so the part table, materials and picking need nothing new.
3. **Width for coverage.** Live strands are drawn `1 / share` times wider.

The share is whatever keeps a hair at or under `kLiveTriangles` (600,000), and no lower than
`kLeastLiveShare` (1/32). Both are in `engine/render/strand_settle.hpp`.

While live, a frame takes the simulation steps of the time since the last frame (at most 16), the part of a
step left over carried to the next frame, so the hair falls at its real pace at any frame rate up to 240.

The live BLAS is made on the render thread when a live settle starts and freed, after the frames in flight,
when it ends. With the switch off nothing of it is allocated.

**How to try it.** Render tab, Scene, "Show hair settling (experimental)"; or start with `--live-hair`. It
is chosen when a settle starts and kept to its end, for hair that settles (a scene file's dForce on). A
figure must be imported by this build for its triangles to be in level-of-detail order; a hair whose lists
are not falls back to the hidden settle. So do Render Image, the turntable and Save Animation Frames, where
nobody watches the frames, and a settle whose live BLAS doesn't fit in GPU memory (said once in the log).

**Where the code is.**

| Piece | Files |
| --- | --- |
| Level-of-detail place and order | `engine/scene/strands.*` (`lodPlace`, `sortByLod`, `Strands::lodOrdered`) |
| Triangles appended in that order | `engine/daz/figure.cpp` (`makeRibbons`) |
| Live share, live triangle counts, live strand list | `engine/render/strand_settle.*` (`liveShare`, `liveTriangles`, `settleTables`) |
| Pacing, and the mode chosen as a settle starts | `engine/render/strand_settle.*` (`SettlePace`) |
| Ribbon shader: strand list and width scale | `engine/render/shaders/strand_settle.h`, `strand_ribbons.slang` |
| Live BLAS made, built, freed; TLAS rows switched to it | `engine/render/gpu_scene.*` (`makeLiveHair`, `recordLiveBuild`, `recordSettleBuild`, `liveRibbonPush`, `settlesLive`) |
| Per-frame live draw | `engine/render/strand_settle_pass.*` (`Draw::Live`) |
| The switch, and who watches | `engine/render/renderer.cpp` (`recordSettle`, `setUnwatched`), `render_settings.hpp` (`liveHair`), `app/still_sequence.cpp` |
| UI and command line | `app/render_panel.*`, `app/main.cpp` |
| Tests | `engine/scene/tests/strands_test.cpp`, `engine/render/tests/strand_settle_test.cpp`, `engine/daz/tests/figure_test.cpp` |

**Limits, as built.**

- Only the settle is live. Posing or animating a figure still re-expands its hair on the CPU and restarts
  the settle from the styled shape.
- Strands are cut, points along a strand are not: the live BLAS shares the full index buffer.
- Live ribbons keep their parts' geometry flags, so a hair material that lets rays through is alpha tested
  as at rest. But they are a share of the strands, each up to 32 times wider, so a moving hair looks
  coarser than the hair at rest, and a small group's one strand may stand for fewer than it is drawn as.
- A frame quicker than a step (over 240 a second) still takes one, so there the hair falls faster than it
  would.
- The moving view's motion vectors don't know the hair moved, so Ray Reconstruction may smear it.
- The live strand list (tens of kB a hair) is uploaded with every settle, switch on or off.

## Measurements

`samples/7TEST.fvscene` (two settling hairs, 16,884 guides, full BLASes of 318 MB and 633 MB as built) on an
RTX 4080 at 1600 x 846, unattended runs with validation on and no other program on the GPU. Both runs exited
with no error logged.

| | Hidden settle (as before) | Live hair |
| --- | --- | --- |
| Settle, wall time | 1.0 s | 4.2 s (paced then by whole steps: 3 a frame at 75 fps is 0.94 of real time) |
| Frames it took | 15 | 317 (about 75 a second) |
| Simulation steps, GPU a frame | 62.9 ms | 3.8 ms |
| Live ribbons, GPU a frame | none | 0.29 ms |
| Live BLASes and TLAS built, GPU a frame | none | 2.39 ms |
| Final ribbons, once | 3.1 ms | 2.9 ms |
| Final BLAS build, once | 37.9 ms | 37.3 ms |

The two live rows sum to 2.7 ms of GPU a frame for these two hairs, against the 37 ms a full rebuild takes.
That is not all a live frame costs. Steps run three at a time cost more each: 3.8 ms for about 3 steps is
about 1.25 ms a step, against 62.9 / 64 = 0.98 ms hidden. Over the settle that is about 1.2 s of steps and
0.85 s of live drawing, so about 2.1 s of GPU against about 1.0 s for the hidden settle. And every live frame
is a frame of the moving view: the frame is traced again, against the live BLASes, and so is the selection's
outline while something is selected; the still starts only once the hair has settled, about 3 s later than
hidden. The hidden settle finishes sooner because it runs 64 steps a frame instead of real time.

Not measured or checked:

- What the hair looks like mid-fall. Only the final picture was looked at; it shows the hair settled.
- The cost of tracing the live BLAS (built for a fast build, not a fast trace) inside the moving view's frame,
  and of the selection's trace each frame.
- An earlier run that shared the GPU with two other instances of the app gave times 30 to 40 times worse, so
  these numbers hold only for a GPU the app has to itself.

## What to take next

Ordered by how much each would move Figure Viewer toward hair that is live all the time:

1. **Keep the simulation running across edits.** Today a moved collider or a new pose restarts the settle.
   The game instead re-skins the targets every frame and carries state over. Here that means keeping the
   settle's points when a new scene version shares the hair's strands, and updating only the rest shape and
   roots from the newly posed cage.
2. **Generate ribbons on the GPU for posed hair too**, so a pose or an animation frame uploads a cage, not
   ribbons. `expandRibbon` already does this for the settle.
3. **Cut points along the strand in the live BLAS** (the game's nearest-point decimation). This needs an
   index buffer of its own for the live hair, and part-table rows that point at it.
4. **Blend render strands from several guides** instead of copying one guide with an offset, so far fewer
   guides need simulating for the same look.
5. **A hair BSDF**, and per-strand random ribbon orientation as the game uses for its ray-traced hair; both
   change the look more than the speed.
6. **Analytic colliders** for the body in place of ray queries, if the settle's rays ever become the cost.
