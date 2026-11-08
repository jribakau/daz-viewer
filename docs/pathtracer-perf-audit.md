# Path tracer: clear performance wins

*Status, checked against the code on 2026-10-29:* four of the six tier-1 items and two tier-2 items
are done (see each item). Open from tier 1: the diffuse exit's frame-only evaluation (5) and,
of little value now, the camera-probe constant (6). The measured numbers live in
`docs/improvements.md` (Done table and "GPU cost per frame"); this page keeps only what the audit
proposed and where each item stands.

## Context

The user asked for an analysis of the RTX path tracer looking for clear rendering-performance
improvements. A read-only audit ran on 2026-10-27 with six finders (traversal, integrator,
materials, lights, host/dispatch, occupancy), a merge pass, and two independent skeptics per
finding: one tried to refute the speed-up, the other judged what it does to the image. A
completeness critic added a final round. 28 raw findings were merged to 22, 12 survived the perf
skeptic, and the critic added 3 more. Each finding was checked against `docs/improvements.md`
(measured / rejected log) and `docs/unreal-ideas.md`, so nothing already measured and turned down
is proposed again.

The headline then: **since the Oct 26 upstream merge, the app ran the ray-query kernel and SER
never ran.** Upstream commit `48b53ac` (merged as `e33c30b`) changed `m_renderTechnique` from
`RayTracing` to `RayQuery`, and the app never sent `ptTechnique`. *Resolved 2026-10-29:* each view
now has its own technique (`m_techniqueStill`, `m_techniqueDlss` in
[renderer_pathtracer.hpp](native/vk_gltf_renderer/src/renderer_pathtracer.hpp)), both
`RayTracing` with SER; `m_renderTechnique` is set per frame from them in `onRender`. The bisection
in improvements.md found a second cause of the still's regression the audit had not: Sobol's
direction table read at run time (renderer 844ebc2). With both fixed a still frame went
235 → 62 ms.

## Tier 1

1. **Technique back to the RT pipeline with SER.** *Done* (renderer 80d0453, d0c9ecc; Done row
   *Each view its own technique*).
   - The audit's option (b), a technique per view, is what shipped, but with RT on both views:
     the per-view split came first with RQ on the still, because with Sobol's table RT was the
     slower still (312 → 361 ms). Once Sobol read no table, the still moved to RT too.
   - `ptTechnique` sets the accumulation's technique and `ptTechniqueDlss` the DLSS frames'. A
     device without SER falls back to RT without reordering; without ray query, to RT.
   - Moving trace 31 → 18.7 ms; still frame 162 → 62 ms.

2. **Fewer OptiX denoises after the hand-off.** *Done*, in a different form (renderer ebda6d5;
   Done rows *A still denoises every 8 samples after the hand-off* and *A still denoises 10 times,
   not 18*).
   - `rtx.ts` `DENOISE_SPP` is 8, not 2, and `scripts/pipeline-baseline.py` sends the same.
   - `AutoDenoiseSchedule::isDue`
     ([denoiser_schedule.hpp](native/vk_gltf_renderer/src/denoiser_schedule.hpp)) denoises at
     each doubling from 4 spp until the hand-off ends, then steps by `max(interval, last / 4)`
     (the audit proposed `last / 2`), and skips a denoise within a step of the cap, which the final
     one covers. A 128-sample still denoises 10 times.
   - No new setting: the geometric step is always on after a hand-off. Covered by
     `tests/test_denoiser_schedule.cpp`.
   - 128-sample still 9.39 → 9.07 s.
   - Still open, separately: each denoise blocks the queue four times (improvements.md, *OptiX
     blocks four times per denoise*).

3. **Sobol: bit-identical, cheaper.** *Done*, in a different form (renderer 5a7e13b).
   - In [sobol.h.slang](native/vk_gltf_renderer/shaders/sobol.h.slang), dimension 0 is
     `reversebits(i)`. Dimensions 1–3 make their direction numbers by each polynomial's recurrence
     in registers instead of the audit's transposed table walked over set bits; the loop still
     walks every bit up to the index's highest.
   - `SOBOL_DIRECTIONS` stays as the test reference: `tests/test_sobol.cpp`
     `TheRecurrenceMatchesTheTable`.
   - Sobol against PCG on the still is now 62.5 against 60.7 ms (improvements.md, *Probes
     2026-10-29*), under the 2 ms that would justify more work here.

4. **Last vertex skips BSDF sampling.** *Done* (renderer 80d0453; Done row *No BSDF sample at the
   last vertex*).
   - In `pathTraceOneBounce`
     ([gltf_pathtrace.slang](native/vk_gltf_renderer/shaders/gltf_pathtrace.slang) ~850) the BSDF
     sample runs under `if(!lastVertex || firstRay)`: the camera ray keeps it for Ray
     Reconstruction's specular-hit guide. The lobe-mixture pdf is skipped at the last vertex
     (`mixturePdf`, ~868), and its light samples take MIS weight 1.
   - `lastVertex` now also covers the DLSS hair cut (`hairCutHere`).
   - Not timed alone. improvements.md's "Smaller items" still lists "the last bounce still runs
     `bsdfSample`", which is out of date.

5. **Diffuse exit evaluates only the frame.** *Open.* At ~455 the walk's exit still runs the full
   `evaluateMaterial`, then the diffuse-exit block keeps the frame (and the base colour only for a
   walk material without `scatterDistance`).
   - Add an exit-mode argument to `evaluateMaterial`
     ([gltf_material_eval.h.slang](native/vk_gltf_renderer/shaders/gltf_material_eval.h.slang)):
     0 = full, 1 = frame, 2 = frame + base colour.
   - That mode skips the other texture fetches and the volume/scatter block.
   - Hoist the albedo material choice above the call.
   - Bit-identical. Expect little: a second material evaluation at every hit cost only +1.6% of a
     still (improvements.md, *Probes 2026-10-29, after the hair cut*), and this saves part of one
     evaluation at skin exits only. Measure before keeping.

6. **Camera-medium probe as a specialization constant.** *Open, low value.* The probe is now its
   own one-thread dispatch (`PathTracer::probeCameraMedium`) that sets `ePtProbeCameraMedium`;
   `computeMain` and `rgenMain` test that flag once at entry and return. The app sends
   `ptCameraMedium: false`, so the probe never dispatches. What is left for a specialization
   constant is one uniform branch per thread; the 1–2% upstream figure the audit cited is not
   verified against this layout. Measure before doing it.

## Tier 2 (each measure-first)

- **Selection ray on every moving frame.** *Done* (renderer 4d036ad; Done row *A DLSS frame
  traces the selection image only while it is read*). `ePtWriteSelection`, decided by
  `selection_write.hpp`: moving trace 30.2 → 27.9 ms.
- **Dwivedi-guided skin walk.** *Done* (renderer 1584747, `ptWalkGuiding` on; Done row *Skin walks
  guided back to the surface*). Skin furnace 3.2× faster; the figure still about even.
- **DLSS variant at 255 registers** (still: 168). *Checked, nothing there:* NVIDIA reports no
  register count for ray-tracing pipelines, and the 255 / 168 are the ray-query build's. DLSS
  Transparency Default left the moving frame the same (30.0 ms), so the clear-glass chain is not
  the cost. The live-state half (*Too much state live across TraceRay*) measured nothing for the
  DLSS guides.
- **One BLAS per mesh with N geometries.** *Partly done:* contiguous groups with the same material
  are now one BLAS (renderer a300155; moving trace −14%, still −11%). Groups with different
  materials are still a BLAS each; merging those needs `GeometryIndex` in the shaders. Large.
  *Probed 2026-10-29, not worth it:* merging also the neighbouring groups whose materials take the
  same shader path (alpha mode, extensions, emissive alike; a temporary switch in `mergePlan`)
  took 1TEST from 514 BLASes to 362 and its 64-sample still (Camera 3, 2560×1440) from 7.5 s to
  7.5–7.6 s: no change. The hair's groups were the ones that overlapped; the rest lie side by side
  over the body and the room, where a ray descends one of them anyway. Merging every group
  regardless of material read 6.5 s, but its face had lost the skin's walk and the eyes: shading,
  not traversal.
- **Where a still's sample goes** (*measured 2026-10-30*, the saved settings: 1TEST Camera 3, the face
  close-up, 2560×1440, 6 bounces, 128 samples, 12.6 s). 93 ms every frame, 92.4 of it the trace; OptiX
  under 1 ms averaged. The wide Camera: 22 ms. No one thing dominates:
  - SER is on and worth 2.2× (`ptUseSER` off: 200 ms).
  - Hair: hidden at 6 bounces 89 → 84 ms, the rays going on to what is behind it. At `ptMaxDepth` 1 it is
    52.8 → 10.7 ms, as fibre events do not count as bounces: that depth is not "the first hit alone".
  - Clothes hidden, `ptHairBounces` 4, `ptSimplifyScatter` off, `ptSampler` 0, `ptFullLobeEval` 0: all
    within 89–96 ms. Measured skin against thin: about 10%.
  - The light tree: off 92 → 77 ms, 22 → 17.5 on the wide view. Not its arithmetic: a cut of 4 is 7.25 s
    at 64 samples against 7.5 at 32, though it scores far fewer nodes. Presumably the samples it sends
    towards lamps that can reach the point, which off are discarded early, and which are its 3.5× less
    noise. The cut went from 32 to 64 for noise (`gltf_scene_io.h.slang`).
  - Bounces: 1 / 3 / 4 / 6: 53 / 75 / 90 / 92 ms, the last two nearly free (5 to 10: 92–94). **2 bounces
    is 107 ms, reproducibly, more than 3**: a cost of how SER reorders, not of the path. Not roulette or
    any shading feature: with `ptUseSER` off the cost just rises, 65 / 91 / 152 / 185 ms at 1–4 bounces,
    and turning off the scatter simplification, diffuse entry, walk guiding, full lobe evaluation, the
    Sobol sampler or shadow transmission leaves the hump in place. It moves with the scene: hair hidden,
    or the light tree off, it sits at 3 bounces (120, 125 ms). The mechanism is inside the driver's
    reorder; we can't see in.
  - Which rays to reorder (*measured 2026-10-30*): `ReorderThread` runs on every traced ray, and that
    is the best tested policy at the bounces anyone runs. Frame ms at 1 / 2 / 3 / 4 / 6 bounces:

    | Skip the reorder on | 1 | 2 | 3 | 4 | 6 |
    |---|---|---|---|---|---|
    | nothing | 54 | 109 | 77 | 91 | 94 |
    | camera rays | 55 | 114 | 83 | 98 | 101 |
    | rays after a fibre event | 69 | 75 | 101 | 120 | 124 |
    | bounces from the third on | 52 | 110 | 78 | 131 | 159 |
    | the ray to the last vertex | 67 | 79 | 112 | 130 | 104 |
    | the first bounce's ray | 54 | 79 | 111 | 132 | 137 |

    Only 2 bounces gains (109 → 75), and the Render tab doesn't offer it. Even the last vertex's reorder,
    with almost no work after it, pays for itself. Don't try to save reorders by ray type again.
- **Where a frame goes by what it shows** (*measured 2026-11-08* with Display › Time, 1TEST at
  1920×1080, the user's render settings; the still at a fixed 4 samples a frame, no Auto SPP or
  adaptive stop). Shares of the frame's GPU time by what each pixel's camera ray met, and the cost of
  those pixels against the frame's average sample, each mesh its own line (by prop and node):

  | View | Frame | Largest shares |
  |---|---|---|
  | Camera 3's pose, still | 286 ms (72 a sample) | the room 31% (0.78×), the face figure's skin 26% (1.51×), its hair 13% (1.05×), the other figure's skin 8% (1.43×), the curtains 6% (0.95×) |
  | Camera 3's pose, orbiting | 14.1 ms trace | the hair 22% (0.99×), the room 22% (0.89×), a figure's skin 9% (0.24×, the thin preview), another hair 7% (0.65×), another skin 6% (0.41×), a bodysuit 5% (0.81×) |
  | Saved view, still | 269 ms | the room 23% (0.87×), curtains 9% (1.13×), three tufted sofas 7%, 6% and 6% (0.95×, 0.83×, 0.88×); 40% in smaller lines (1.04×) |
  | Saved view, orbiting | 4.3 ms trace | the room 58% (0.96×), curtains 6% (0.14×), the sofas 2-3% each (0.2-0.45×) |

  No hot spot: nothing on either view costs more than about 1.5 times the average sample. The still's
  skin is the dearest, because it traces more rays, not dearer ones. By the Time view's counts
  (`--pixelTimeCount`, renderer b4de82b), a skin sample traces 13.7 rays against the frame's 8.8:
  7.5 walk steps, 2.7 shadow rays, and the rest bounces. Walk guiding off added 4.6 steps and 11% of
  the skin's time, so a step costs about a third of an average ray. The walks are then about 8% of
  the still, in line with "measured skin against thin: about 10%" above. Skipping the reorder on walk
  steps is the one ray type the table above didn't try, but every other skip lost there. The time is
  wall time charged to the first hit, so shadow rays through hair onto skin count as skin.

  The first reading of this table (11-08) had the skin at 2.8× and a sofa at 2.7×. Those were the
  script's numbers, not the renderer's: it keyed lines by name, and two figures' bodies (then both
  "Genesis9") and three sofas share a name, so it added their costs.
- **Aerial perspective sun shadow ray.** *Done* (renderer 858e991). It was one `TraceShadow` per
  camera path whenever the sun's share was nonzero; now it is a roulette on what the ray can add
  (`contributionTraceChance`). The ray is traced always once the air's sun term is
  `ptAerialSunShare` (0.05) of the sample's light, otherwise with the chance term / (share × rest)
  and weighed by one over it. That is unbiased, and the added noise stays under 5% of the pixel.
  Only the physical sky uses it. On 10TEST at 1920×1080 (ABBA × 3) the still's 4-sample frame went
  188.6 → 185.3 ms (−1.8%). The moving frame (about 1.5 ms of trace) moved by less than its
  noise, and the image mean was the same. A small win, as expected: the ray is one of many on the
  still and the moving frame has little air to cross.
- **Rebuild refit BLASes and the TLAS once the pose settles.** *Open.* The TLAS is rebuilt each
  sync; the BLAS half is `blasRefitsBeforeRebuild`, off by default (improvements.md, *Deforming
  BLASes are rebuilt only when asked*). A refit-vs-rebuild BLAS measured the same on the still
  (63.9 against 63.8 ms).
- **Opacity micromap baker** for hair, lashes and cutouts. *Open* (improvements.md, *Opacity
  micromaps for hair and lashes*). Bake from texture alpha only and gate per instance, so a factor
  edit doesn't invalidate it. Traversal through the lock is about half the moving trace, so this
  is still the likeliest hair win; most hair ribbons are already `FORCE_OPAQUE` (only the cap
  blends), which narrows what it can save.

## Checked and rejected by the skeptics

Of these, improvements.md's rejected table has only the SER coherence hint and skin as
FORCE_OPAQUE; `ptOptimalShader` and the ray-cone mip are in its open list as measured. The rest are
recorded only here.

- Shadow-ray cutoff inside skin: the app's settings (thin skin on DLSS frames, diffuse exit on)
  mean almost none of these rays exist.
- Texture mip from the ray cone: already measured as noise.
- SER coherence hint: already measured, and measured again on 2026-10-29 with Khronos' layout:
  nothing.
- `ptOptimalShader`: already measured.
- Hair BSDF invariants, lobe-mixture value reuse, clearcoat normal fetched twice, light-pick
  rebuild, env texel fetch before the hemisphere test, OptiX guide images: each real but
  negligible. (Hair BSDF terms shared by the light and BSDF samples were later tried and made the
  still 17% slower.)
- Back-side light samples on thin skin: the proposed change is biased.
- Skin as FORCE_OPAQUE: already measured.

## If items 5 or 6 are taken up

- Files: `native/vk_gltf_renderer/shaders/gltf_pathtrace.slang`, `gltf_material_eval.h.slang`
  (5); `gltf_pathtrace.slang` and `src/renderer_pathtracer.cpp` pipeline creation and stale-pipeline
  detection next to `m_pipelineUseSER` (6).
- Build: `pnpm renderer:build`. Both views' shaders are embedded, so the exe must be relinked; an
  A/B that swaps shader source measures nothing.
- Timing, which the user can't check by eye: one `--quick` harness run per exe, comparing the
  still frame and the moving trace.
- Stage by explicit path. Parallel sessions share the worktree.
