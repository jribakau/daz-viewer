# The renderer forks' boundary (decided 2026-10-27)

Item 3 of [foundations-roadmap.md](foundations-roadmap.md). **nvpro_core2 stays tracked: its
upstream is merged as it ships. vk_gltf_renderer becomes ours: NVIDIA's changes are reviewed and
ported by hand, area by area, and no longer merged.** Revisit it if upstream moves toward a
retained scene of its own, or if porting by hand costs more than the merges did.

---

## Why

Measured on 2026-10-27, against `upstream/main` of each.

| | nvpro_core2 | vk_gltf_renderer |
| --- | --- | --- |
| Our divergence | 15 files, about 1,200 lines; 13 commits ahead, none behind | 303 files, about 62,000 lines, most of it our own code: 25,400 in `figure/`, 10,400 in `src/fv_*`, 11,000 in tests |
| Where both sides work | Little: our changes are in nvshaders' BSDF and environment sampling, nvvk's environment tables, nvapp's headless loop | The same files: the path tracer's shaders (3,000 of our lines; upstream touched them in 7 of its last 13 syncs) and the render core (3,800; 11 of 13) |
| How upstream ships | 26 commits in six months | 13 syncs in six months, up to 438 files and 89,000 lines each |
| What a merge costs | Small | The last one, 10f2de0, conflicts in 11 hunks of the path tracer's pipeline code alone ([upstream-10f2de0.md](upstream-10f2de0.md)) |

nvpro_core2 is a library we use as designed, so tracking it costs little and brings NVIDIA's fixes
for free. vk_gltf_renderer is a sample whose architecture the app is replacing piece by piece: its
glTF scene (roadmap item 2), its pipeline management, its integrator. Merging a sample we are
rewriting means resolving conflicts in code that is leaving.

## Where the boundary runs

| Area | Where | Decision |
| --- | --- | --- |
| nvpro_core2, whole | `nvvk`, `nvapp`, `nvutils`, `nvslang`, `nvimageformats`, `nvgui`, `nvshaders` (the BSDF library) | **Track.** Merge `upstream/main` as it ships; keep our changes small and offer them upstream |
| Denoisers | `src/dlss*`, `src/optix_denoiser*`, `src/oidn_denoiser*`, `src/denoiser_handoff*`, `src/vk_cuda*` | **Port closely.** Take every upstream change here: NVIDIA's SDK updates land in these files, and our changes are small |
| Sky and environment | `src/sky_*`, `src/sun_position*`, `src/env_baker*`, `src/gltf_environment_sky*`, their shaders | **Port closely.** Our change is 24 lines in two sky shader headers (the sun disc's brightness, the walk's instance mask). One exception: `sky_sun.cpp`'s lookup of the sun in the scene may change with the retained scene |
| Path tracer | `shaders/gltf_pathtrace.slang`, `pathtrace_functions.h.slang`, `light_pick.h.slang`, `thin_scatter.h.slang`, `hair_bsdf.h.slang` and their helpers | **Own.** Port upstream's ideas by hand: ours has grown into a DAZ-oriented integrator (skin walks, hair fibres, per-point light picking) |
| Render core | `src/renderer*.cpp` (with `renderer_selection.cpp`, what the host calls for picks, selection and the gizmo), `src/resources.hpp`, `src/sample_schedule.hpp`, `src/settings_registry*`, `src/gpu_memory_tracker*`, `src/main.cpp` | **Own.** Both sides rewrote pipeline creation; ours keeps the embedded variants and the warm-up |
| Scene and upload | `src/gltf_scene*` (but not `gltf_scene_external_assets.cpp`), `src/tinygltf_*`, `src/scene_*` (the retained scene's `scene_retained*`, `scene_import_gltf*`, `scene_export_gltf*`, `scene_clip_player*`, `scene_residency*` among them), `src/gltf_material_cache*`, `src/gltf_image_loader*`, `src/gltf_create_tangent*`, `src/staging_config.hpp`, `src/timeline_pipeline*`, `src/ies_profile*`; the scene-upload shaders `update_render_instances.comp.slang`, `snapshot_prev_transforms.comp.slang`, `skinning.comp.slang`, `morph.comp.slang`, `world_matrix_io.h.slang`, `gltf_scene_io.h.slang` | **Own.** This becomes the retained scene of roadmap item 2 |
| Gizmo, camera, helper lines | `src/gizmo_*`, `src/camera_controls*`, `src/gltf_camera_utils.hpp` | **Own.** The host drives them |
| The windowed editor | `src/ui_*` (Scene Browser, Inspector, Help, presentation mode, dock layout), `src/gltf_interactivity*`, `src/hover_picker*`, `src/gltf_animation_pointer*`, glTF 2.1 (`src/gltf_scene_external_assets.cpp`, `src/gltf_version*`), `src/gltf_compact_*`, `src/undo_redo*`, `src/mcp_timing*` | **Freeze.** Keep them as the renderer's own debugging tools, port nothing to them, and delete what the owned scene makes obsolete. `mcp_timing`'s tools (`vk_gltf_list_timers`, `vk_gltf_measure`) are a contract with the app's measurement scripts: their names and replies stay |
| Already ours | `figure/`, `src/fv_*`, `src/frame_stream*`, `src/frame_present*`, `src/present_*.hpp`, `src/mcp_scene*`, `src/blob_store.hpp`, their tests | **Own** |

## How it works from now on

- **nvpro_core2:** `git fetch upstream && git merge upstream/main` on `figure-viewer`, as before.
- **vk_gltf_renderer:** no more merges from `upstream/main`; 48b53ac stays the last merge base.
  Each upstream sync gets a short review like [upstream-10f2de0.md](upstream-10f2de0.md): what it
  changes, by the areas above, and what to port. A port is its own commit, named after the upstream
  commit (`Port 10f2de0: ...`), so `git log --grep "Port "` lists what was taken.
- **Last upstream commit reviewed:** 10f2de0 (2026-10-26). Update this line with each review.
- **Fixes worth offering upstream.** These are bugs in NVIDIA's code that the fork fixed, generic
  enough to help any user; offering them keeps the samples closer, but filing anything is the
  owner's call:
  - the thin lens focusing on a sphere, and the aperture disc's axes read transposed (`samplePixel`);
  - the clearcoat normal map read in the base layer's bent frame;
  - no tangents for anisotropic materials without a normal map (`createMissingTangentsForModel`);
  - hair lobe probabilities that don't sum to 1 (`hairOrders`);
  - DLSS history kept across frames that never evaluated it (`Dlss::evaluate`);
  - directional lights dropped behind transmitting surfaces in the rasterizer.

## What this means for 10f2de0

Under this boundary 10f2de0 is ported, not merged. From its six changes:

- **Port:** the denoiser-guide compile gate taken from the variant being built, if our variant
  handling can still switch renderers mid-build; the camera-medium probe's factor test, keeping our
  thin-preview flag (the app runs the probe off, so this is for the renderer on its own).
- **Compare first:** the parallel sibling variant builds, against our own start-up warm-up.
- **Not now:** the optimized shader on by default. It waits for Slang modules (roadmap item 9),
  so it never compiles from source at run time.
