# Path tracer: clear performance wins

## Context

The user asked for an analysis of the RTX path tracer looking for clear rendering-performance
improvements. A read-only audit ran with six finders (traversal, integrator, materials, lights,
host/dispatch, occupancy), a merge pass, and two independent skeptics per finding: one tried to
refute the speed-up, the other judged what it does to the image. A completeness critic added a
final round. 28 raw findings were merged to 22, 12 survived the perf skeptic, and the critic
added 3 more. Each finding was checked against `docs/improvements.md` (measured / rejected log)
and `docs/unreal-ideas.md`, so nothing already measured and turned down is proposed again.

The headline: **since the Oct 26 upstream merge, the app runs the ray-query kernel and SER never
runs.** Upstream commit `48b53ac` changed `m_renderTechnique` from `RayTracing` to `RayQuery`
([renderer_pathtracer.hpp:249](native/vk_gltf_renderer/src/renderer_pathtracer.hpp)). The app
starts the renderer `--headless`, which skips the ini, and never sends `ptTechnique`. The live
`native.log` says "RQ pipeline warm-up". SER, measured on Oct 24 as worth a third of the trace
(9.2 → 13.8 ms moving without it), exists only in `TraditionalRaytracer`. Harness runs either
side of the merge show the still about 4.7× slower per sample, but that comparison is confounded
by the switch to measured skin.

## Scope: tier 1 (implement now)

Each item is small and either bit-identical, noise-only, or a timing-only change.

1. **Technique back to the RT pipeline with SER.**
   - Measure first: `scripts/pipeline-baseline.py --quick --param ptTechnique=1` against a run
     without it, same build. About 2 minutes each. This is allowed under the QA rules because the
     user can't judge timing by eye.
   - If the pipeline wins both modes: change the default at `renderer_pathtracer.hpp:249` to
     `RayTracing`. `startPipelineWarm` (`renderer_pathtracer.cpp` ~1313) reads it at attach, so
     both embedded builds warm the RT pipelines. A device without SER falls back to the pipeline
     without reordering, which is the pre-merge behaviour.
   - If ray query wins only the moving view (thin skin is the "surfaces" case): choose the
     technique per frame. Use RayQuery on DLSS frames and RayTracing with SER on accumulation
     frames, decided where `ePtScatterAsThin` is set (~2733). `VariantCacheEntry` already holds
     both pipelines and the SBT, so the switch is a handle swap. Warm DLSS as RQ and the still as
     RT.
   - Image: identical estimator. `tests/render/*.py` already cross-check both techniques.

2. **OptiX denoise every 2 spp after the hand-off.** `AutoDenoiseSchedule::isDue`
   ([denoiser_schedule.hpp](native/vk_gltf_renderer/src/denoiser_schedule.hpp)) doubles up to
   32 spp, then fires every `interval` samples. `rtx.ts:55` sends 2. Each `denoiseOneShot` runs
   `vkQueueWaitIdle` and synchronous copies (logged at about 44 ms each: drain 11, OptiX 27.5,
   copies 5).
   - Add a geometric mode after the hand-off: denoise when
     `samples >= last + max(interval, last / 2)`, which is about 1.5× steps.
   - Send it from `rtx.ts` and from `scripts/pipeline-baseline.py:94`, so the harness matches the
     app.
   - The final image is always denoised (`denoiseFinal`), so the converged still is unchanged.
     Only the refresh rate of the still's preview changes.
   - Extend `tests/test_denoiser_schedule.cpp`.

3. **Sobol: bit-identical, cheaper.** `sobolBits` walks every bit of a scrambled 32-bit index, so
   a warp runs about 124 table steps per decision. In
   [sobol.h.slang](native/vk_gltf_renderer/shaders/sobol.h.slang):
   - Dimension 0 becomes `reversebits(i)`.
   - Dimensions 1–3 use a transposed `uint3 SOBOL_DIR123[32]`, walked over set bits only
     (`j &= j - 1`, `firstbitlow`).
   - Keep `sobolBits` as the test reference. In `tests/test_sobol.cpp`, add a `countr_zero` shim
     and an equality test on random and edge-case indices.
   - Still only: DLSS frames use PCG.

4. **Last vertex skips BSDF sampling.** Wrap the BSDF-sample scope in `pathTraceOneBounce`
   ([gltf_pathtrace.slang](native/vk_gltf_renderer/shaders/gltf_pathtrace.slang) ~767–911) in
   `if(!lastVertex)`. Drop the now-redundant depth term in `mixturePdf` (~785), and skip the RR
   draw when the loop ends anyway.
   - Noise-only, because the RNG stream shifts. Already listed in improvements.md's "Smaller
     items".

5. **Diffuse exit evaluates only the frame.** At ~423 the walk's exit runs the full
   `evaluateMaterial`, then keeps N/Ng/T/B/Ns (and baseColor only when the walk material has no
   `scatterDistance`).
   - Add an exit-mode argument to `evaluateMaterial`
     ([gltf_material_eval.h.slang](native/vk_gltf_renderer/shaders/gltf_material_eval.h.slang)):
     0 = full, 1 = frame, 2 = frame + base colour.
   - That mode skips the other texture fetches and the volume/scatter block.
   - Hoist `albedoMaterial` above the call.
   - Bit-identical.

6. **Camera-medium probe as a specialization constant.** Add `[[vk::constant_id(2)]] int
   USE_CAMERA_PROBE` guarding the branches in `computeMain` and `rgenMain`.
   - Set it in `createRqPipeline`, `createRtxPipeline` and the warm-up lambda from
     `m_probeCameraMedium`.
   - Add it to stale-pipeline detection next to `m_pipelineUseSER`.
   - The app always sends `ptCameraMedium: false`. Upstream measured the branch at 1–2% of
     throughput.

## Tier 2 (follow-ups, each measure-first; not in this change)

Medium or large items, or gains nobody has measured. Record them in `docs/improvements.md` under
"GPU cost per frame":

- **Selection ray on every moving frame:** every DLSS frame is `ePtFirstFrame`, so it traces
  `traceSelectionRay` per pixel. Gate it on a new `ePtWriteSelection` flag, driven by whether
  anything reads the selection (selection or hover). Keep the depth write on `firstFrame`.
- **DLSS variant at 255 registers** (still: 168). Suspect: the clear-glass primary-surface
  replacement chain inlined at the first hit (~545–561). Check first by setting DLSS
  Transparency to Default and reading the register count in native.log. Pair with improvements.md's
  "Too much state live across TraceRay".
- **Aerial perspective sun shadow ray:** apply Russian roulette (unbiased). Only the physical sky
  uses it.
- **Rebuild refit BLASes and the TLAS once the pose settles** (improvements.md already lists the
  BLAS half).
- **One BLAS per mesh with N geometries** instead of one per material group. Needs
  `GeometryIndex` in the shaders. Large.
- **Opacity micromap baker** for hair, lashes and cutouts (already open). Bake from texture alpha
  only and gate per instance, so a factor edit doesn't invalidate it.
- **Dwivedi-guided skin walk.** Unreal-ideas says to do it only after the walk is shown to matter.

## Checked and rejected by the skeptics (add to improvements.md's table)

- Shadow-ray cutoff inside skin: the app's settings (thin skin on DLSS frames, diffuse exit on)
  mean almost none of these rays exist.
- Texture mip from the ray cone: already measured as noise.
- SER coherence hint: already measured, and it doesn't run under ray query.
- `ptOptimalShader`: already measured.
- Hair BSDF invariants, lobe-mixture value reuse, clearcoat normal fetched twice, light-pick
  rebuild, env texel fetch before the hemisphere test, OptiX guide images: each real but
  negligible.
- Back-side light samples on thin skin: the proposed change is biased.
- Skin as FORCE_OPAQUE: already measured.

## Files touched (tier 1)

- `native/vk_gltf_renderer/src/renderer_pathtracer.{hpp,cpp}`: technique default or per-frame
  choice; probe specialization constant.
- `native/vk_gltf_renderer/src/denoiser_schedule.hpp` and the matching settings registration
  (allow the geometric mode).
- `native/vk_gltf_renderer/shaders/gltf_pathtrace.slang`, `sobol.h.slang`,
  `gltf_material_eval.h.slang`.
- `native/vk_gltf_renderer/tests/test_sobol.cpp`, `tests/test_denoiser_schedule.cpp`.
- `src/lib/native/rtx.ts`, `scripts/pipeline-baseline.py` (denoise schedule).
- Docs:
  - `native/vk_gltf_renderer/docs/benchmarking.md`: note the default technique.
  - `docs/improvements.md`: Done entries, tier-2 items, rejected rows.

Stage by explicit path. Parallel sessions share the worktree.

## Verification

- Build: `pnpm renderer:build`. The DLSS shader is embedded, so the exe must be relinked.
- Unit tests: the renderer gtest suite (`test_sobol`, `test_denoiser_schedule`), plus vitest if
  `rtx.ts` changes.
- Timing, which the user can't check by eye:
  - one `--quick` harness A/B for the technique before choosing (a) or (b);
  - one `--quick` run after all tier-1 changes against the pre-change baseline, comparing the
    still's spp/s and time to 64 spp, and the moving view's Path Trace ms.
  - Check native.log for the technique ("RTX pipeline" vs "RQ pipeline") and the DLSS input
    mode.
- Hand-over for the user's eye:
  - the still should converge to the same image;
  - the still's preview updates less often after 32 spp;
  - skin, hair and eyes look unchanged in both views.
