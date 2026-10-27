# Upstream renderer commit 10f2de0 (2026-10-27)

A read-only review of NVIDIA's commit 10f2de0 to vk_gltf_renderer, "Optimized shader on by default,
built in the background; IOR fix" (Martin-Karl Lefrançois, 2026-10-26). It is the only upstream
commit missing from our fork at 41c17d2, the renderer commit the app pins. Taken as it stands, it
would make the app compile a path-tracer shader from Slang source before the next frame whenever a
scene change alters which material features are in use. It also does not merge cleanly: four files
conflict, and the real overlap is the path tracer's pipeline code, which both sides rewrote.

Nothing was merged. Code is referenced by symbol. Nothing here was built, timed or rendered: the
behaviour comes from the commit's message and code.

*Since decided:* the renderer is no longer merged from upstream ([fork-boundary.md](fork-boundary.md)).
That doc says which of this commit's changes to port, which to compare first, and which wait.

---

## What the commit changes

1. **The optimized shader is on by default.** The path tracer can compile a shader specialised to
   the scene, with the material features it doesn't use compiled out, so it runs faster. The
   setting (`ptOptimalShader`, `Settings::optimalShader`) defaulted to off; now it is on.
2. **It builds in the background.** In the windowed app the optimized shader compiles while the
   all-features shader keeps rendering the same image, then swaps in without restarting a still's
   accumulation. The UI shows "building in the background", "active" or a failed build; a failed
   build keeps the all-features shader, and Reload Shaders retries.
3. **Automated runs still build it up front.** A headless, scripted or benchmark run builds the
   optimized shader before its first frame, so it renders and times only the shader it asked for
   (`Settings::backgroundOptimalShader` off, set from `automatedRun` in `main.cpp`).
4. **Shader variants build their pipelines in parallel.** When the DLSS or the regular variant is
   built, the other one's pipeline is built at the same time on its own thread. That shortens a
   cold start with DLSS Ray Reconstruction plus OptiX or OIDN.
5. **A fix for switching renderers mid-build.** The denoiser-guide compile setting now comes from
   the variant being built, not live state, so switching renderers during a build no longer breaks
   the DLSS variant.
6. **The IOR fix.** When an accumulation starts, a probe (`probeCameraMedium`) checks whether the
   camera sits inside a transmissive medium. A texel with no transmission, such as the logo on
   Khronos's CompareIor ball, made the probe pass the near wall, so the ball rendered as a mirror.
   The probe now decides from the material's factors, not the textured values at the hit. The
   render test `volume_transmittance.py` gains that case.

It touches 15 files, most of the change in `src/renderer_pathtracer.cpp`.

## What it would mean for Figure Viewer

- **The app gets the up-front build, not the background one.** The app starts the renderer with
  `--headless --frames 0 --stream` (`src-tauri/src/native.rs`), and upstream counts any headless
  run as automated. So the background build is off and the optimized shader is built before frames
  render.
- **The new default applies, whatever was saved.** An automated run does not load saved settings
  (`persistSettings = !automatedRun`), and the app never sends `ptOptimalShader`. The optimized
  shader would therefore be on in every app session.
- **It would rebuild on scene changes.** The shader is specialised to the scene's material
  extensions, and the app composes the scene again whenever a prop is added or removed or something
  is worn. Each composition that changes the extension set would compile before the next frame,
  likely a stall of seconds on the stream (not measured).
- **It compiles from source.** Our fork embeds two prebuilt path-tracer shaders, so the app's usual
  variants need no Slang and no `.slang` files at run time ([native/README.md](../native/README.md),
  What our forks change). The optimized shader is never one of those, so it needs Slang and the
  shader sources beside the executable. Where they are missing, the build fails and the
  all-features shader stays.
- **It bypasses our start-up warm-up.** Our fork pre-builds the pipelines of the two embedded
  shaders while the app starts (`PathTracer::startPipelineWarm`). With the optimized shader on, the
  first path-traced frame asks for a variant the warm-up did not build.
- **The IOR fix does not reach the app today.** The app sends `ptCameraMedium` off
  (`src/lib/native/rtx.ts`), so the probe never runs there. It still matters for plain glTF scenes
  in the renderer on its own.

## Merge conflicts

A dry-run merge of upstream `main` into 41c17d2 conflicts in four files; seven more that both sides
changed merge on their own.

| File | Hunks | What clashes |
| --- | --- | --- |
| `src/renderer_pathtracer.cpp` | 11 | Both sides rewrote pipeline creation. Ours: the warm-up threads (`startPipelineWarm`, `joinPipelineWarm`), the embedded-variant shortcuts (`isEmbeddedDlssVariant`, `isEmbeddedBaseVariant`), the SPIR-V disk cache and the pipeline-cache saves. Upstream: `buildRtxPipeline` and `buildRqPipeline`, `compileSpirv`, the sibling prefetch (`startPrefetch`, `finishPrefetch`) and `updateOptimalFallback`. |
| `shaders/gltf_pathtrace.slang` | 1 | In `probeCameraMedium`, ours passes the thin-preview flag (`ePtScatterAsThin`) to `evaluateMaterial`; upstream moves that call inside its new factor test. The merged version has to keep the flag in the new spot. |
| `docs/denoising.md` | 1 | How a variant swap works: ours releases evicted variants through the frame ring, upstream describes the parallel sibling build. The two paragraphs need rewriting into one. |
| `tests/README.md` | 1 | Both added rows to the render-test table: ours `volume_walk_exit.py`, upstream an updated `volume_transmittance.py`. Keep both. |

The other shared files (`docs/developer.md`, `src/main.cpp`, `src/renderer.cpp`,
`src/renderer.hpp`, `src/renderer_pathtracer.hpp`, `src/resources.hpp`,
`src/scene_shader_macros.cpp`) merge without conflicts, but still need reading against our changes.

## Options when taking it

Whatever the choice, the merge itself is the same work: resolve the pipeline code in
`renderer_pathtracer.cpp`, keep the thin-preview flag in the shader, and rewrite the two doc
passages. The choice is what the app does with the optimized shader afterwards.

| Option | What changes | Cost | Risk |
| --- | --- | --- | --- |
| A. Keep it off in the app | The app adds `ptOptimalShader: false` to the parameters it sends on entering RTX (`src/lib/native/rtx.ts`, as it does for `ptCameraMedium`). | One line in the app | None beyond today: the app renders as it does now |
| B. Background build for the stream host | The fork treats a `--stream` session as interactive: `setBackgroundOptimalShader(!automatedRun \|\| streaming)` in `main.cpp`. | A few lines in the fork, plus shipping Slang and the shader sources with the app | Background compiles after each scene change; the speed gain on figures is not measured |
| C. Take upstream as it is | Nothing beyond the merge | None | Stalls before frames after scene changes; failed builds where the sources are missing |

To decide:

- Merge 10f2de0 now, or wait for more upstream commits and take them together.
- Option A or B for the optimized shader. B assumes the packaged app can ship Slang and the
  `.slang` sources, which it does not today (not verified against a packaged build).

## Where this was checked

- **Upstream:** [nvpro-samples/vk_gltf_renderer](https://github.com/nvpro-samples/vk_gltf_renderer),
  commit 10f2de09dfa3dca04f14e485580862f17c05752f on `main`, fetched into the renderer clone as the
  remote `upstream`.
- **Our fork:** [jribakau/vk_gltf_renderer](https://github.com/jribakau/vk_gltf_renderer) at
  41c17d2. Its merge base with upstream is 48b53ac ("DLSS 310.9.16 with RR preset F").
- **The dry run:** `git merge-tree` and a merge in a throwaway worktree, since deleted.
- **Read, not run:** `automatedRun` and `setBackgroundOptimalShader` in `src/main.cpp`,
  `backgroundOptimalShader` and `optimalShader` in `src/resources.hpp`, and `updateOptimalFallback`
  in `src/renderer_pathtracer.cpp`, all on upstream `main`.
