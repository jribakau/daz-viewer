# Slang modules for the path tracer (investigated 2026-10-27)

A read-only investigation of item 9 of [foundations-roadmap.md](foundations-roadmap.md), "Slang
modules with link-time specialization". The row claims an optimized shader without a run-time
compile, and that it takes upstream's optimized shader. Neither holds as written. Linking
precompiled modules is still a Slang compile at run time; Slang ships with the renderer whatever is
chosen; upstream's optimized shader uses no modules; and the app never runs the optimized shader at
all. The cheap wins found on the way, a SPIR-V cache that survives a relink and one more embedded
variant, need no modules.

Nothing was built, timed or rendered for this. Timings come from existing harness logs
(`output/baseline/*/native.log`); code is at renderer fc7cba5 and referenced by symbol. **Read**
means read in code, logs or Slang's docs and source; **inferred** means reasoned and not checked.

---

## Verdict

- **Link-time specialization is still a compile at run time.** Loading `.slang-module` files skips
  Slang's front end: preprocessing, parsing, type checking and IR generation. Everything after it
  still runs for each new variant: reading the IR back, `linkIR`, substituting the constants
  (`replaceGlobalConstants`), `simplifyIR` and SPIR-V output (slang-emit.cpp :939, :998, :1287 at
  v2026.13), then the driver's pipeline build. Setting an `extern static const` also needs a small
  config module parsed from a string per variant; no API sets one without it (Slang issue #8675,
  open). Read.
- **Slang ships either way.** The exe imports `slang-compiler.dll` (35 MB) statically through
  `slang-compiler.lib` (nvpro_core2 `cmake/FindSlang.cmake`); the only delay-loaded DLL is cudart.
  `slang-glslang.dll` (11 MB) is copied next to it too. Modules would only replace the `.slang`
  sources in a package. Read.
- **Upstream's optimized shader is a plain macro recompile**, and our fork already has it. What
  upstream's 10f2de0 adds is "on by default" and a background build, neither of which needs modules.
- **The immediate effect is about zero today.** The app never turns the optimized shader on, and on
  the figure scene it leaves the expensive features (volume, scatter, hair) compiled in.

## How variants work today

`PathTracer::compileShader` clears the shared `nvslang::SlangCompiler`'s macros and sets:

- `AVAILABLE_SER`, `WIREFRAME`, `USE_VISUALIZE`, `USE_OMM`;
- `USE_GUIDE_SHADER` and `USE_DLSS_SHADER` (`appendPathTracerDlssShaderMacro`);
- the 17 `GLTF_USE_*` feature gates, only when `Settings::optimalShader` is on
  (`appendPathTracerOptimalMacros`, `src/scene_shader_macros.cpp`). Upstream has 15; ours adds
  `DETAIL` and `HAIR`.

`HAS_DLSS_MOTION` is a build-wide define for the raster shader only. The gates default to their
`MAT_EXT_*` layout flags (all on) in `shaders/gltf_eval_config.h`; `MAT_EXT_*` fixes the material
struct layout and is never turned off, so a gate only drops work.

The SPIR-V comes from, in order:

1. the embedded DLSS build `gltf_pathtrace_slang_dlss`, when the wanted variant is exactly
   `{dlss, guide}` (`isEmbeddedDlssVariant`);
2. the embedded base build `gltf_pathtrace_slang`, when it is exactly `{guide}`
   (`isEmbeddedBaseVariant`);
3. the SPIR-V disk cache under `<cacheDir>/shaders` (`loadCachedSpirv`);
4. `compileFile("gltf_pathtrace.slang")`. A failed compile falls back to the embedded build.

Both embedded builds are compiled by slangc at -O0 (`CMakeLists.txt`, the `compile_slang` calls)
and are taken only on a GPU with SER. `VariantKey::sameShader` compares feature sets exactly;
`SceneFeatureSet::isSupersetOf` exists but nothing calls it.

What the app uses on an SER GPU:

| Variant | When | Source |
| --- | --- | --- |
| `{dlss=1, guide=1}` | The moving view with DLSS | Embedded |
| `{dlss=0, guide=1}` | The OptiX still | Embedded |
| `{dlss=0, guide=0}` | Refine with the denoiser off (`refining()` in `src/lib/native/rtx.ts`) | **Not embedded:** the disk cache, or a from-source compile, run synchronously in `prepareFrame` in a headless session after an in-memory cache miss |
| Opacity-micromap variant | Authored `EXT_mesh_opacity_micromap`, on either scene backend | From source |

[native/README.md](../native/README.md) leaves the third row out of its list of from-source
variants. When the `.slang` sources are missing that variant fails to compile and the embedded
build (guides on) stands in, so the image still renders. The sources are found beside an installed
tree (`getShaderDirs`: `<exe>/vk_gltf_renderer_files/shaders` and the exe's folder, where
`cmake --install` puts them) or through the relative path back to the source tree; a plain copy of
`_bin/Release` has neither.

**The optimized shader is on in the app since 2026-11-16.** The renderer's default stays off
(`optimalShader = false`, `src/resources.hpp`; the headless run never loads saved settings), and the
app sends `ptOptimalShader` with the Render tab's settings (`src/lib/native/rtx.ts`). It took a
planet's near view a third faster (improvements.md, *`ptOptimalShader` is off by default*). While a
scene's variant builds, the full build draws (`PathTracer::chooseOptimalStandIn`), so no frame waits
on its compile: that is the renderer's form of upstream's `m_optimalFallback` below.

**Specialization constants already in use:** `[[vk::constant_id(0)]] USE_SER` and
`[[vk::constant_id(1)]] USE_DLSS_TRANSP` (`shaders/gltf_pathtrace.slang`). Changing one rebuilds
only the pipeline, not the shader (the stale-pipeline path). Only the raygen stage (and the ray-query
compute stage) is given `pSpecializationInfo`; the two any-hit stages are not.

## Upstream's optimized shader

Read on `upstream/main` (48b53ac). 10f2de0 is not in the local clone; it was read from the GitHub
patch.

- **What it specializes on:** a gate is on when any material carries the matching extension:
  `KHR_materials_*`, `KHR_materials_volume_scatter` for scatter, `KHR_texture_transform` on any
  texture slot for texture transform. Scatter then turns on volume, and volume turns on transmission
  (`detectSceneFeatures`, `src/scene_feature_detection.cpp`). Ours reads `FV_materials_detail` and
  `FV_materials_hair` for the two extra gates.
- **How:** the whole of `gltf_pathtrace.slang` recompiled from source with each gate passed as an
  explicit `-DGLTF_USE_X=0/1`. No modules, no `import`, no `extern`/`export static const`, no
  specialization constants for the gates.
- **What 10f2de0 adds:** on by default; while the optimized variant builds, `makeVariantKey`
  substitutes the all-features key (`m_optimalFallback`), which works as a superset since the gates
  only drop work; the build runs in the background with its DLSS sibling (`updateOptimalFallback`,
  `startPrefetch`, `finishPrefetch`); headless runs build it up front. It keeps an in-memory cache
  of 8 variants and no disk cache. [upstream-10f2de0.md](upstream-10f2de0.md) covers what that
  would mean for the app.
- **Claimed gain:** "Scatter: 14-20% with SER on, ~32% with SER off. Surfaces: ~20% on the
  pipeline, more on ray query, where the compiled-out features mostly free registers" (upstream
  `docs/benchmarking.md`).

## What the logs show

From 122 harness runs in `output/baseline/*/native.log`.

| Step | Cold | Cache hit |
| --- | --- | --- |
| Slang compile of the path tracer | 0.96–1.64 s (51 misses) | 2.4–11 ms from the disk cache (33 hits, most 2.4–3.9 ms) |
| Driver RTX pipeline build | 2.9–12.9 s (35 misses) | 7.4–275 ms, median about 13 ms (214 hits) |

- **Most Slang compiles were relinks.** 40 of the 51 Slang misses were followed by a pipeline-cache
  hit: the SPIR-V had not changed, but `spirvCacheKey` hashes the exe's size and modification time,
  so every relink threw the disk cache away and the 1.0–1.6 s Slang compile was the whole stall.
  Only 11 misses were followed by a driver build.
- **A genuinely new variant is dominated by the driver.** The four optimized-shader compiles took
  0.96–1.49 s in Slang, then 4.7–8.4 s in the driver. Each run missed twice per feature set, once for
  the DLSS variant and once for the base.
- **The figure scene keeps the expensive gates.** Every optimized run logged
  `scene uses [transmission,volume,scatter,clearcoat,specular,ior,detail,hair,dlssGuide]; 9
  GLTF_USE_* gates off`. Volume, scatter and hair, the gates with the most code behind them, stay
  on.
- **Gain on figures, single runs from the same exe** (path-trace ms, all features → optimized):

  | Run | Moving view | Still |
  | --- | --- | --- |
  | "hot", 4 bounces, exe aab0e98 | 46.4–47.6 → 44.3 | 45.8–46.9 → 41.3 |
  | "p5", 20 bounces, exe 9c6db6e | 9.15 → 9.26 | 19.95 → 18.02 |

  So 0–12%, against upstream's 14–32% on scenes where the expensive features compile out. These are
  single runs; how much is noise is unknown.

## What modules would take

- **Rewriting the gates.** They are preprocessor `#if` blocks, which run before Slang's front end,
  so a precompiled module bakes in their values. 109 `#if` lines name `GLTF_USE_*`,
  `USE_GUIDE_SHADER` or `USE_DLSS_SHADER`: `gltf_pathtrace.slang` 41, `pathtrace_functions.h.slang`
  36, `gltf_material_eval.h.slang` 22, `gltf_raster.slang` 8, `surface_opacity.h.slang` 2.
  `gltf_eval_config.h` adds 19 defaults and 17 `#error` guards. Counting `WIREFRAME`, `USE_OMM`,
  `USE_VISUALIZE`, `AVAILABLE_SER` and `HAS_DLSS_MOTION` too makes 133. Each becomes `if (kX)` on an
  `extern static const bool`.
- **Gated declarations.** Some gates guard struct fields (`PathTracerState`, `GuideOutput`,
  `GuideScratch`, `SampleResult`), the `VolumeMedium` type, whole functions and the
  `hair_bsdf.h.slang` include. All are local values, not ray payloads or host ABI, so the fields can
  simply always be present; the code says the gating exists to cut live registers, so register
  parity with the `#if` build needs measuring. Inferred.
- **Slang bugs.** `Conditional<T, cond>` failed on `&&`, `||` and `!` (#9855, open); PR #9833,
  merged 2026-02-03, fixed `&&` and `||`, and our Slang 2026.13 should include it (inferred from the
  release order). The one `!` gate wraps code, not a field. Link-time types have open bugs of their
  own (#13276, #10749, #9580, #12134) and can be avoided.
- **What likely stays a variant.** `USE_OMM` adds a capability and execution mode through
  `spirv_asm` inside the entry points; whether Slang drops that in a dead branch is not verified.
  `USE_VISUALIZE` gates a payload field. `WIREFRAME` is convertible: its include has no bindings.
- **nvpro_core2 and the build.** nvslang compiles one module from source in a fresh session per
  compile and has no API to load, compose or link precompiled modules. `compile_slang` writes SPIR-V
  headers only, not `.slang-module` files. Under [fork-boundary.md](fork-boundary.md) nvpro_core2 is
  tracked, so the API would be a small change offered upstream, or a linker kept in the renderer.
- **Version lock.** Precompiled modules are tied to the Slang build that wrote them.
- **Porting.** Once our gates no longer look like upstream's, porting its path-tracer changes by
  hand gets harder.

## Approaches

Every approach still pays the driver's pipeline build for each new variant, 2.9–12.9 s cold. It can
be hidden (the start-up warm-up `startPipelineWarm`, a background build) but not removed.

| | A. Modules + link-time constants | B. Vulkan specialization constants | C. Built-in variant set | D. C + background build |
| --- | --- | --- | --- | --- |
| At run time | Load module IR, parse a config module, link, Slang back end, driver build | Driver build with `pSpecializationInfo`; no Slang | A lookup: exact built-in match, else the smallest built-in superset (`isSupersetOf`), else all features | C, plus 10f2de0's background build of the exact set when sources are present |
| Ships | Slang DLLs + `.slang-module` files | Slang DLLs today (could be delay-loaded) | Slang DLLs; no sources | Slang DLLs; sources for the background build |
| Slang latency | Saves an unmeasured front-end share of 1.0–1.6 s, first time per variant only | None | None | None for built-in sets |
| Dead code | Slang folds the constants and removes dead code even at -O0 (read in source, not tested) | Left to the driver, usual on NVIDIA but not guaranteed; `spirv-opt --freeze-spec-const -O` as a fallback | Identical to today's macro build | Identical |
| Work | Rewrite ~109 gates; nvslang module API; CMake module output | The same rewrite; spec info on both any-hit stages, which reach most gates | More `compile_slang` runs; one selection function; one gate list shared by CMake and `kPathTracerFeatureMacros` | C + port 10f2de0's fallback and prefetch |
| Size | L | L | S to M | M |
| Risks | Register parity; Slang bugs; version lock | Register parity; driver DCE | About 2.8 MB of exe per variant; helps only if few feature sets cover most scenes | Background compiles after scene changes |

## Recommended next steps

Listed, not started.

1. **Measure first.** An interleaved A/B of the optimized shader on the figure scene, three runs or
   more per arm: `scripts/pipeline-baseline.py --quick` against `--quick --param
   ptOptimalShader=true`, same exe. Below about 8% the optimized shader isn't worth turning on for
   figures and steps 3–4 drop. If A stays on the table, `slangc -report-perf-benchmark` on
   `gltf_pathtrace.slang` shows the front end's share in seconds.
2. **Independent of the optimized shader (S).**
   - Take the exe's size and modification time out of `spirvCacheKey` and bump
     `kSpirvCacheVersion`. The key still covers the Slang build tag, macros, options, targets and
     search paths, and `.deps` stamps every source. Check how `.deps` treats the entry file first.
     This removes the relink stall seen in 40 of 51 logged compiles.
   - Embed `{dlss=0, guide=0}` as a third `compile_slang` run (`-DUSE_GUIDE_SHADER=0`) next to
     `isEmbeddedBaseVariant`, so refining with the denoiser off never compiles on the app thread.
     Move the embedded-variant choice into a pure function with a gtest.
3. **If the A/B pays (S to M):** C with the figure feature set × {DLSS, base} built in and the
   smallest-superset fallback; then turn the optimized shader on for the app (the default, or
   `rtx.ts` sending `ptOptimalShader`). D if packages ship sources.
4. **Only if many feature sets turn up, or C's exe growth is too much:** B before A, prototyped on
   one heavy gate (`SCATTER` or `VOLUME`) with register counts from the pipeline-executable log.
   Item 8's material model will rewrite the gates anyway, so a gate rewrite before it is likely
   wasted.

## Open questions

- May the packaged app ship the `.slang` sources? That decides between C alone and D, and is the
  real form of the "ship Slang and shader sources" decision in the roadmap.
- Beyond DAZ figures, which scenes matter: props or environments with sheen, iridescence,
  anisotropy or texture transform? That sets C's variant list.
- What exe size is acceptable for built-in variants, at about 2.8 MB each and two per feature set?
- Fetch upstream again? 10f2de0 is needed in the clone to port its background build.

## Where this was checked

- **Our fork:** `src/renderer_pathtracer_shaders.cpp` (`compileShader`, `makeVariantKey`,
  `isEmbeddedDlssVariant`, `isEmbeddedBaseVariant`, `spirvCacheKey`, `loadCachedSpirv`,
  `startPipelineWarm`), `src/renderer_pathtracer.cpp` (`prepareFrame`), `src/renderer_pathtracer.hpp` (`VariantKey`),
  `src/scene_shader_macros.cpp`, `src/scene_feature_detection.cpp`, `src/resources.hpp`,
  `src/main.cpp`, `src/utils.hpp` (`getShaderDirs`), `CMakeLists.txt`, the shaders named above;
  `dumpbin /dependents` on `_bin/Release/vk_gltf_renderer.exe`.
- **nvpro_core2:** `nvslang/slang.cpp` and `slang.hpp`, `cmake/FindSlang.cmake`.
- **The app:** `src/lib/native/rtx.ts`, `src-tauri/src/native.rs`, `src-tauri/tauri.conf.json`.
- **Upstream:** `upstream/main` (48b53ac) and commit 2b12eab, which introduced the optimized shader;
  10f2de0 from the GitHub patch.
- **Slang 2026.13:** the user guide's link-time specialization and SPIR-V chapters, `slang.h`,
  `slang-emit.cpp`; issues #8675, #9855, #5795 and PR #9833.
- **Logs:** `output/baseline/*/native.log`, including the `*-optimal` runs.
