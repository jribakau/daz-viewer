# Retained scene plan (roadmap item 2, 2026-10-27)

Item 2 of [foundations-roadmap.md](foundations-roadmap.md): the renderer owns a retained scene,
uploads it to the GPU piece by piece, and keeps glTF only as an import and export format. Today
every structural edit (a wear, a new lamp, a reparent) runs `fv::composer::compose` over every prop
and `GltfRenderer::loadModel` over the result, which waits for the GPU to go idle and rebuilds every
buffer, texture binding and ray-tracing structure.

**Status 2026-10-28: done in code, P0 through P7.** FV sessions run on the retained scene only (the renderer's `fv-native`); the
legacy backend's FV paths are deleted. On 2026-11-01 the legacy backend itself was deleted, so what
follows describes `nvvkgltf::Scene` and its helpers as they were. Open: the by-eye checks of P3a–P6 (the owner's), P3a2's
variant-hitch measurement, and the questions P2 left for later. Each phase's status is in its
section.
The plan was written from the code (renderer 41c17d2, nvpro_core2 and daz-viewer as then checked out)
and twelve investigation reports, before anything was built. Every size, duration and saving
marked *est.* is still an estimate unless its phase says it was measured. The fork boundary it works inside
is [fork-boundary.md](fork-boundary.md): the scene and upload area is ours to rewrite, the windowed
editor (`src/ui_*`) is frozen, nvpro_core2 is tracked. Open items it closes or touches are in
[improvements.md](improvements.md); the measured wear numbers are from
[pipeline-roadmap.md](pipeline-roadmap.md) §7.

Difficulty as in the roadmap: **S** = hours, **M** = a day or two, **L** = multi-day, **XL** = a
multi-week rework.

---

## The plan in one page

**The approach.** Build a second scene backend beside today's, prove it piece by piece, then move
the Figure Viewer path onto it. Today's backend is `nvvkgltf::Scene` over a `tinygltf::Model`, with
`SceneVk`, `SceneRtx`, `AnimationVk` and `TransformComputeVk` below it. It stays, for the frozen
windowed editor and `--scenefile`. The new one has three layers:

- `RetainedScene`, Vulkan-free: entities over a shared, revisioned asset store, with generational
  handles;
- a residency layer that turns each frame's changes into GPU work: persistent slots with holes, a
  capacity-sized TLAS, one BLAS per primitive with a lifecycle, deferred frees everywhere. It talks
  to the GPU only through a `GpuBackend` interface, implemented for Vulkan and by a recording fake;
- `SceneGpuView`, the one read interface both renderers, the silhouette, the pickers and DLSS
  motion use. The legacy backend implements it first, so the A/B is a setting.

**The order is by risk.** Each concern is proven on its own before the next one builds on it:
residency first (P3, importing today's composed glTF), then the direct feed from host state (P4,
still a full rebuild per change), then incremental structure (P5). A GPU-free oracle checks each.

| Phase | What | Size *(est.)* |
| --- | --- | --- |
| **P0** | In three shippable parts. **P0a:** scopes, report keys, `pnpm renderer:test`, then the rebaseline on that build. **P0b:** guard rails: headless sessions run their deferred frees, the frozen UI off in stream sessions, FV runtime code out of `ui_renderer.cpp`, the scene bypasses refused. **P0c:** the bug fixes the rewrite would inherit, and the TLAS always rebuilt instead of updated, each re-measured against P0a | L |
| **P1** | Seams on today's code, no visible change: `SceneGpuView` and an inventory of every legacy-scene accessor, the `GpuBackend` header with its fake, the host's index plumbing extracted and tested, the scene export built fresh from host state | L |
| **P2** | `RetainedScene`, the glTF importer, the figure feed, the exporter. Test-only, proven against `parseScene` and `buildGltf` | XL |
| **P3a** | Retained residency for static content behind `sceneBackend=auto`, which falls back to legacy for content it can't take yet. **P3a1:** geometry, slots, BLAS/TLAS, materials and textures at scene replace, lights, emissive. **P3a2:** the incremental texture store, spans, OMM, the variant policy. Host edits reach retained through a one-way bridge from the legacy CPU scene | XL |
| **P3b** | Deformation on retained: skins, morphs, clips, host uploads, motion, tangents that follow dials. FV runs retained by default | L |
| **P4** | The host on handles. A structural change still rebuilds every prop, but from host state through the feed: no `buildGltf`, compose or `parseScene` on the live path. From here FV sessions have no legacy backend; content retained can't take is imported degraded, with a notice | L |
| **P5** | Incremental structure: add, remove, reparent, reorder, duplicate, wear, take off, geografts | L |
| **P6** | Delete what is dead; finish the docs | M |
| **P7** | Measured optimisations, each behind a setting: arenas, compaction, periodic BLAS rebuilds, a per-frame build budget | S–M each |

**What the user sees.** Wears stop rebuilding the scene; adding a lamp, a camera or a model stops
stalling; opening a scene composes zero times instead of once per parent change; the camera, the
playing clip and the selection stop resetting on unrelated edits; model material edits persist;
exports match the screen. The protocol keeps its ids, topics and job-end semantics; clip ids become
stable numbers (protocol 9), which needs one app helper for two callers, shipped with the renderer.

**Where the time goes now.** A hair wear costs about 310 ms on the render thread with the compose,
of which wearBase plus commit is 136 ms; a scene's `loadModel` is about 0.25 s; `buildGltf` with hair
is 38 ms. The 1.35 s / 1.1 s figures in foundations-roadmap.md are stale (the 1.1 s was the hair's
strand directions, now on the wear's worker). The GPU's BLAS and TLAS build sits outside every scope
and has never been measured. P0a measures all of it again on one scene.

**A defect the whole design depends on.** nvapp's headless loop (`nvapp::Application::headlessRun`)
never calls `freeResourcesQueue()`; only the windowed loop does. `--stream` is headless only, so every
`submitResourceFree` closure in an FV session waits until `resetFreeQueue(0)` at exit. Every deferred
free from `SceneVk`, `SceneRtx`, `TransformComputeVk`, the rasterizer and the path tracer is held
today (inferred from the loop; P0b measures it). The retained design retires everything through that
queue, so P0b fixes it before anything relies on retirement.

---

## What the code does today

Only what the plan depends on; each point was checked in the code.

**A structural change.** `FvHost::Impl::requestCompose` → `Impl::compose` → `buildGltf` per figure
(on `std::async`) → `fv::composer::compose` + `addSun` → `GltfRenderer::loadModel`. `loadModel`
calls `vkQueueWaitIdle`, `cleanupScene(true)`, `Scene::takeModel` → `parseScene`, which first runs
`createMissingTangentsForModel` and then builds the primitive key map (so primitive keys, dedup and
vertex sets include the generated `TANGENT` accessor), then `finalizeSceneSetup` →
`createVulkanScene` → `buildAccelerationStructures`. The BLAS and TLAS builds are only *enqueued* on `m_loadPipeline`;
`GltfRenderer::onRender` `drain()`s it in headless runs (`isAutomatedRun`) and `poll()`s it in
windowed ones, outside every `fv::timing` scope. Nothing on the GPU side can append:
`SceneRtx::createBottomLevelAccelerationStructure` starts with `destroy()`,
`AnimationVk::createGpuBuffers` with `destroyGpuBuffers()`, and `SceneGpu::rebuild` destroys every
BLAS and the animation buffers in every mode.

**The per-frame paths that already exist.** `Scene::DirtyFlags` →
`GltfRenderer::updateSceneChanges` / `reconcileAnimationGpuState` → `SceneVk::syncFromScene`,
`SceneRtx::syncTopLevelAS`, `TransformComputeVk::dispatchTransformUpdate`. Host live edits go
through `queueVertexUpload` → `applyPendingSceneEdits` (`uploadRuns`, `m_liveVertices`).
`fv::Figure::Changes{nodes, meshes, rebound}` is already an incremental feed in scene-graph indices.
The figure's scene graph is append-only: `Figure::commitWear` pushes nodes, meshes and materials;
`Figure::removeItem` sets `Node::removed`, erases the item and edits `hiddenPolys`.

**Index contracts the shaders rely on.**
- The render-node index is the TLAS instance index (`InstanceIndex()`), the ObjectID pixel minus
  one, the silhouette bit, the `prevRenderNodeObjectToWorld` slot, `EmissiveTriangle::renderNodeID`
  and the `alphaHashU` seed.
- `instanceCustomIndex` (24 bits) is the `renderPrimID`, which indexes `m_blasAccel`, the `SceneVk`
  vertex and index buffers, `renderPrimitives[]`, `PrevPositionsVk` and the skin tasks.
- `EmissiveTriangle` (shaders/gltf_scene_io.h.slang) stores references (`renderNodeID`,
  `renderPrimID`, `triangleID`) and the alias table; the sampler reads live geometry and live
  transforms. Only the alias weights, computed from accessor positions in
  `SceneVk::uploadEmissiveTriangles`, go stale after dials.

**Buffers and limits.**
- `SceneVk::createVertexBuffers` creates one buffer per attribute per vertex-set owner and one u32
  index buffer per render primitive; a vertex set's other members copy the owner's handles
  (`Scene::vertexSetOwner`, "owner has the lowest id"). Every attribute and index buffer goes up in
  one unchunked `appendBuffer`, while one append must stay under `kFrameUploaderBlockSize`
  (256 MiB, src/staging_config.hpp; `BufferCircularAllocator::subAllocate` asserts it).
- `Rasterizer::renderNodes` binds each primitive's own position and index buffers at offset 0 and
  draws with `firstIndex = vertexOffset = 0`.
- `SceneVk::ensureRenderNodeBuffer` sizes exactly and gets a new address on every count change;
  materials and texture infos are grow-only, and a `MaterialUpdateResult::topologyChanged` (a
  texture slot appearing or disappearing) makes the caller rebuild the whole material cache.
- Texture-info slots in `GltfShadeMaterial` are `uint16_t`; `addTextureInfoImpl` casts without a
  check. Bindless textures: `m_maxTextures` (100,000, clamped in `createDescriptorSets`), arrays
  `PARTIALLY_BOUND | UPDATE_AFTER_BIND | UPDATE_UNUSED_WHILE_PENDING`.

**The TLAS.** `SceneRtx::rebuildTopLevelAS` recreates the TLAS when the instance count changes;
otherwise it patches dirty rows of the CPU shadow `m_tlasInstances` into the instance buffer and
UPDATEs, unless `anyActiveStateChanged` (an instance's reference flipped between null and non-null).
With the GPU transform path, `update_render_instances.comp.slang` writes the transforms straight
into the instance buffer and `cmdUpdateTlasFromInstanceBuffer` UPDATEs from it; the CPU shadow is
then stale for those rows, and `Scene::mergeGpuStaleNodesIntoDirty` brings the CPU mirror current
before the next CPU sync uploads them. An empty scene builds one dummy instance (mask 0), because a
zero-size instance buffer is rejected. `canUseGpuTransformPath` requires `tlas.size() ==
renderNodes.size()`. No code queries `maxInstanceCount`.

**The transform compute pass.** `update_render_instances.comp.slang:main` runs for every
`i < renderNodeCount` and reads `pc.mappings[i].nodeID` with no check. It rewrites
`outRenderNodes[i]` (matrices, `materialID` and `renderPrimID` from the mapping) and the instance
row's transform; it keeps `accelerationStructureReference`. A hole in a slot array must therefore be
handled here explicitly (see "Slots").

**The frame contract.** `FvHost::onUpdate` runs before `GltfRenderer::onRender` every frame
(`nvapp::Application::headlessRun`). `onRender` ORs `applyPendingSceneEdits`, `updateAnimation` and
`updateSceneChanges` into `changed` and records a frame only `if(changed || frameChanged)`. In
raster with DLSS off, `updateFrameCounter` stops after frame 1, so a change nobody reports is never
drawn and `FrameStream` sends nothing. The path tracer writes the ObjectID image on frame 0 only.

**The frozen editor in `--stream`.** `GltfRenderer::onUIRender` returns before `renderUI()` only in
benchmark mode. The frame-top `applyPending*` calls (texture rebuild, texture tail, sampler, sky)
run before that point, so gating `renderUI` cannot affect them. What a gate must keep is
`m_cameraManip->updateAnim()`, which `ui_renderer.cpp` calls inside the UI path.
`selectSceneNodeFromScript` fills `selectedRenderNodes` itself. FV runtime functions live in the
frozen `ui_renderer.cpp`: `pickAt`, `applyClickPickResult` (calls `m_pickObserver`),
`updateSelectionFromPick` (runs whenever FvView's pick observer returns false: on a miss, and always
in `pick == "mesh"` mode; it reads the legacy scene and `SceneSelection`, and calls the Scene
Browser's `focusOnSelection`), `hasValidScene`, `isInteractivityPlaying`, `selectedNodeIndex`,
`setGizmoHooks`, `visibleSceneBounds`, `getRenderNodeBbox`, `fitCamera`, and the setters FV calls
(`gizmoInput`, `setPickObserver`, `setShowGizmo`, `setHelperLines`, `setDepthOfField`,
`setVisualization`, `setWireframe`, `setShowGrid`, `setShowAxis`). The `SceneSelection` event
callback that fills `selectedRenderNodes` on `NodeSelected` is installed *inside* `renderUI`, every
frame (`m_sceneSelection.setEventCallback`, no other caller), so a gate on `renderUI` alone would
leave it uninstalled.

**Export.** `FvHost::Impl::exportGlb {scene:true}` → `GltfRenderer::save`, which calls
`Scene::setSceneCameras` on the live model and installs a hook running `withoutSun` and
`writeEnvironmentSky`; `Scene::save` writes into `m_model` itself (no referenced assets). The live
model is mutated (critic (1)8–9, (3)1). `syncTinyGltfImageDimensionsFromLoadedImages` (a free
function in gltf_scene_vk.cpp, called from `SceneVk`) writes image sizes back into the model, and
export reads them. `GltfRenderer::save` is also the frozen editor's File > Save, which writes the
current view into the live model's cameras on purpose.

**The legacy scene behind every gate.** Far more than the index-keyed consumers read
`nvvkgltf::Scene`. `GltfRenderer::onRender` returns after `clearGbuffer` when
`!getScene() || !getScene()->valid()`, so without a legacy scene nothing renders. `pickAt` returns on
`!hasValidScene()`; `applyClickPickResult` and `updateSelectionFromPick` dereference `getScene()`
unchecked. `selectedNodeIndex`, `visibleSceneBounds` (and with it `fitCamera`),
`updateGizmoAttachment`, the silhouette's node count, `aerialPerspectiveEyeAltitudeKm`,
`sceneBounds`, the path tracer's bounds, the rasterizer's `getScene() == nullptr` gates,
`benchmarkMemorySamples` and the `Scene: … GPU memory` log line all read it. At 41c17d2 `getScene()`
appears 73 times in renderer.cpp, 10 in renderer_rasterizer.cpp, 4 in sky_sun.cpp and 2 in
renderer_pathtracer.cpp; FV code reaches the scene through `editScene()`.

**Shader variants.** `PathTracer::makeVariantKey` includes OMM presence
(`wantOpacityMicromapShader` → `sceneVk.opacityMicromap().hasAny()`) always, and the scene's
feature bits only when `settings.optimalShader` is on (off by default, persisted; the app never sets
it). On a variant cache miss, `PathTracer::prepareFrame` calls `vkQueueWaitIdle` and, headless,
compiles synchronously on the render thread.

### Every idle wait, and whether the FV path reaches it

The plan promises no idle wait on a structural edit. These are all of them outside third-party code
(`vkQueueWaitIdle` and `vkDeviceWaitIdle` across `src/`):

| Site | What triggers it | FV path? | Retained plan |
| --- | --- | --- | --- |
| `GltfRenderer::loadModel` | every structural edit | **Yes, every compose** | Kept for scene replace through P4; gone from structural edits in P5 |
| `GltfRenderer::silhouette` | selection bitmask grows | **Yes**, when the node count grows | Capacity-sized, grown with a deferred free (P3a) |
| `rebuildVulkanSceneInternal` | editor merges; `applyPendingTextureRebuild` when a model gets its first texture | **Rarely** (a bake into an untextured model) | Retained adds a texture without a rebuild (P3a); legacy keeps it |
| `PathTracer::prepareFrame` | variant cache miss | **Yes**, when OMM presence or (optimal mode) a feature bit changes | For incremental edits, the compile job of "Shader variants under incremental edits" (P3a2); a scene replace handles a miss as today until P5 |
| `loadSceneFile`, `appendSceneFile` | CLI scene, `vk_gltf_add_scene` | Only through the parameter / MCP bypass | Refused while `FvHost` is attached (P0b) |
| `SceneVk::destroyBufferDeferred` / `destroyImageDeferred` / `releaseSamplerDeferred`, `SceneRtx::destroyTlasResourcesDeferred`, `TransformComputeVk::destroyGpuBuffers`, `cmdSnapshotPrevObjectToWorld`, `PrevPositionsVk::freeLater` | fallback when no deferred-free callback is wired | No: the callback is wired in `SceneGpu::init` (`SceneVk`, `SceneRtx`), in `GltfRenderer` (`TransformComputeVk::setDeferredFree`) and in `PrevPositionsVk::init`. In headless sessions its closures then never run before exit (B53) | The retained backend asserts the callback at all its wiring sites instead of falling back; P0b makes the headless loop drain it |
| `refreshBakedEnvironment`, `uploadHdrEnvironment` | sky and HDR changes | Yes, but not scene structure | Out of scope |
| `Rasterizer::onRender` (dome view change), `renderShadowMap` (size change), `reloadShaders`, `PathTracer::reloadShader` | settings and user actions | Settings only | Unchanged |
| Denoisers (`Dlss` size changes: `updateSizeNr`, `updateSizeRr`, `releaseRrInnerGBuffer`, `updateSizeSr`; `OptiXDenoiser::ensureTargets` and `denoiseOneShot`, every accumulate frame; `OidnDenoiser::ensureTargets`), `EnvBaker::setResolution` / `commit`, gizmo grid and line init, `FrameStream::onDetach` | settings, stills, teardown | Yes, not structural | Unchanged |
| `addSceneFromFile`, `onFileDrop`, `renderUI` scene switch, `renderMenu` new scene | windowed editor | No | Legacy only |
| `finalizeSceneSetup`, `createSceneFromDescriptor` failure branches; `onDetach`; `TransformComputeVk::deinit` | errors and teardown | Teardown | Unchanged |

`SceneRtx::cmdBuildBottomLevelAccelerationStructure`, the budgeted BLAS pass, has no wait (a report
inferred one): it allocates the scratch on the first pass and reuses it, because the passes run
only after recording.

---

## Target architecture

### Ownership and threading

| State | Owner | Thread | Truth for |
| --- | --- | --- | --- |
| Figure `SceneGraph`, `BuiltMesh` (mutated by `MorphSet`), `PoseRig`, wardrobe | `fv::Figure` (figure library) | app; pool for morph flushes | figure shape, pose, wardrobe |
| Props, `p:N`, `CameraProp`, `LightProp`, parent, order, visibility | `FvHost` (`Impl::props`) | app | the protocol |
| Imported source models | the host's import cache (`ImportPackage` per path) | worker → app | import, model export |
| Entities, components, assets, current geometry, materials, textures, skins, clips, lights | `RetainedScene` (renderer, `src/scene_*`) | app only, asserted | what is drawn |
| Slots, buffers, BLAS/TLAS, descriptors, deform tasks, retire queue | residency (`src/scene_residency*`, `*_vk`) | app; recorded into the frame command buffer | derived; the host never writes it |
| `nvvkgltf::Scene` | legacy backend | app | windowed editor, `--scenefile`, and FV until P4. In P3a–P3b retained sessions it is a CPU-only mirror and the host's only mutation API; a one-way bridge carries its edits into `RetainedScene` (see "Coexistence") |
| Undo | the app (`src/lib/undo`); item 6 later | — | — |

- Every mutating `RetainedScene` and residency entry point asserts the owner thread id in debug
  builds. The legacy editor's detached workers (`addSceneFromFile`, `onFileDrop`) never touch it.
  Hydra's change tracker is single-threaded for the same reason.
- Workers produce immutable payloads only: `std::shared_ptr<const MeshPayload>`, decoded images,
  `ImportPackage`s, lowering inputs. The app thread moves them into the store.
- `SceneVk::prefetchImage` stays the one cross-thread entry (under `m_prefetchMutex`), now feeding
  the texture store.
- New files go in the fork boundary's **Own** rows: `src/scene_*` (already holding
  `scene_selection`, `scene_feature_detection`, `scene_shader_macros`), `src/renderer*.cpp`,
  `src/fv_*`, `figure/`. The retained scene is not glTF, so it does not take the `gltf_scene_*`
  prefix. Names: `src/scene_retained*` (the store), `src/scene_import_gltf.*` (the importer),
  `src/scene_residency*.{hpp,cpp}` (Vulkan-free planning) and `src/scene_residency_vk.*`
  (`RetainedSceneVk`, `VulkanGpuBackend`), `figure/feed/` (the figure-side half
  of the feed), `src/fv_figure_feed.*`, `src/fv_scene_map.*`. D1 also adds the scene-upload shaders
  (`update_render_instances.comp.slang`, `snapshot_prev_transforms.comp.slang`,
  `skinning.comp.slang`, `morph.comp.slang`, `world_matrix_io.h.slang`, `gltf_scene_io.h.slang`) to
  the "Scene and upload" Own row.

### Identity: three tiers that never mix

1. **Protocol ids (host, unchanged).** `p:N` (from `propCount`, reset by `scene.clear`, which the
   app's `UndoStack.clear` relies on), `i:N`, `m:i`, topic node and mesh ids. For a figure they are
   scene-graph indices, for a model the source file's indices. Clip ids become stable numbers
   (below). All are prop-local and stable for the prop's life.
2. **Store handles (renderer API, never on the wire).** `rs::Handle<Kind>{uint32 index, uint32
   gen}` for `EntityId`, `MeshId`, `MaterialId`, `TextureId`, `SamplerId`, `SkinId`, `ClipId`,
   `LightId`, `CameraId`. Slot-map storage; freeing bumps the generation, so a stale handle fails
   `valid()` (assert in debug, logged no-op in release). An index is never reused with the same
   generation within a session, which item 6's journal needs.
3. **GPU slots (shader-visible, residency-internal).** `InstanceSlot` (the render-node index, with
   every meaning listed under "Index contracts"), `PrimSlot` (`renderPrimID` = BLAS slot =
   `instanceCustomIndex`, refused at ≥ 2^24), `MaterialSlot`, `TextureSlot`, `SamplerSlot`,
   texture-info spans, `TransformSlot` (`RenderNodeGpuMapping.nodeID`). All come from
   `nvutils::IDPool` (lowest free id first, so the high-water mark (HWM) stays small). They are
   persistent with holes: never swap-removed, never renumbered while live. A slot returns to its pool
   only after it **retires**: a frame cycle later, and after the async readbacks of that window
   (picks, hover) are done.

**Why holes and not dense arrays.** Every slot index is captured by something long-lived: the TLAS,
the emissive table, DLSS history, the ObjectID image (frame 0 only), async picks, the raster
recording. Swap-remove silently retargets all of them. Unreal's GPU Scene keeps a persistent
primitive index with holes up to a high-water mark for the same reason.

**Owner tags replace index arithmetic.** Every entity, mesh and material record carries
`OwnerTag{prop, kind, localIndex}`: the scene-graph index for a figure, the source-file index for a
model. A pick or a gizmo target maps back to (prop, topic node, `m:i`) through the tag. This removes
`FvView::notePick`'s `materialID - p.materials` and the assumption that a prop's render nodes and
materials are contiguous, which is already false when other props ride on it (`compose` pushes
child-prop links before `mergeUnder` appends content roots; critic (4)).

**Revisions.** `m_sceneGeneration` keeps meaning "scene replaced". `RetainedScene` adds
`structureRevision` (any add or remove) and `boundsRevision`.

### The asset store: sharing and revisions

| Asset | Content | Shared by | Revision |
| --- | --- | --- | --- |
| `MeshRecord` | CPU streams: positions, normals, tangents, u32 indices; UVs kept when tangents need them. Joints, weights, UV1 and colours are staged at upload and dropped. `Submesh{firstIndex, indexCount, localMaterial}`; bounds; flags `deformable` (skinned, morph targets, or receives host uploads: every figure mesh) and `needsTangents` | Static meshes: every instance (DAZ instances, duplicated model props) shares streams and prims. Deforming meshes: one `DrawerGeometry` (output streams + prims) per drawing entity, replacing `Scene::assignDeformedRenderPrimitives` | `contentRev` (vertices), `indexRev` per submesh (geografts), `layoutRev` (stream set) |
| `MaterialRecord` | Payload: a `tinygltf::Material` whose texture `index` fields name entries of the record's `TextureTable` (decision D2). Derived once per revision: shade struct, texture-info span, TLAS flags and mask (`getInstanceFlag` / `getInstanceMask` bodies), raster bucket key (`computeMaterialBucketKey`), feature bits, emissive flag | Per prop (copied at instantiate; duplicates get their own, because `FvMaterials` edits are per prop) | bumped by `setMaterial` |
| `TextureTable` | `TextureRef{TextureId, SamplerDesc, colour space}` per entry; a payload's `index` indexes this table, so source indices are kept and never rebased | One per import package or figure | append-only within its owner |
| `TextureRecord` | Key: `SceneVk::ReuseKey` fields (absolute path, mtime, size, sRGB, mips), or a content hash for embedded bytes (today embedded images are never adopted). Image, view, slot, sampler slot, two-channel flag, mean luminance, refcount, **width and height** (export reads them from here, not from a model) | Everything, by refcount | immutable; an edit makes a new texture |
| `SkinRecord` | Joint `EntityId`s, IBMs, joint count, checked against each other | Per mesh instance | bumped by `setInverseBindMatrices` |
| `ClipRecord` | Samplers ported from `AnimationSystem::parseSamplersAndChannels`, channels targeting `EntityId` + path or a drawer's morph weights, range, owner tag | Per prop instance | immutable |
| `LightRecord`, `CameraRecord` | KHR punctual + IES fields, `extras.radius`, `shown`, `isSkySun`; the **real** intensity of a hidden light stays here, only the GPU pack writes 0. Cameras exist for export and look-through only | Per prop | per edit |

- **Why the payload stays a glTF material.** `MaterialCache::populateShaderMaterial` (13 tests),
  `getInstanceFlag`, `computeMaterialBucketKey`, `detectSceneFeatures`, `fv::mat::toGltf` and the
  exporter all keep working. What leaves the runtime is the *Model* (indices, accessors, offsets),
  not the material schema. Item 8 replaces the payload behind the same record.
- **BuiltMesh identity.** `Figure::wearBase()` shares `geo` pointers between the live graph and the
  snapshot, morphs write `BuiltMesh` in place, and the strand caches (`g_strands`, `g_welds` in
  gltf_build.cpp) key on the `BuiltMesh*` address with `weak_ptr` guards. The feed therefore treats
  pointer identity as "same asset" and a content change as a revision of it, never as a new asset.
- **Refcounts and the texture grace list.** Entities reference meshes and materials; materials
  reference textures. A texture whose count reaches zero moves to a **grace list** bounded by bytes
  (setting `textureGraceMB`), replacing `SceneVk::retainImagesForReuse`, so a re-wear or an undo of a
  take-off finds its textures resident. Meshes and materials are **not** parked: an undo of take-off
  is a re-wear and an undo of remove is a fresh figure load under a new `p:N`, both of which run
  `Figure::wear` or load on the worker and append new `BuiltMesh` objects, and mesh identity is
  `BuiltMesh` pointer identity, so a parked mesh would never be matched (decision D9). Freed meshes
  and materials go at retire. Content-keyed parking (item rel + geometry options + figure revision)
  is item 6's hook, with `Figure::restoreItem`. The cooked-texture cache can defeat the grace list:
  `TexCache::evict` (src-tauri/src/texcache.rs) deletes cooked files over its cap, a re-cook changes
  the mtime, and the `ReuseKey` then misses. A miss only costs a decode, so the design tolerates it;
  keying textures by the cooker's entry key instead is an open question (app-side report).

### Entities and instances

- **Entity:** parent, ordered children, local TRS or matrix, own `visible`, cascaded visibility (as
  `KHR_node_visibility` today), name, owner tag, optional components: `MeshInstance{MeshId,
  per-submesh MaterialId, optional SkinBinding, morph weights, GPU-instancing locals}`, `Light`,
  `Camera`, joint marker. A figure is a root (×`kCentimetre` as `loadFigure` does), bones as
  entities, drawn nodes with mesh instances: one to one with today's glTF nodes, so the transform
  code is ported, not reinvented.
- **World matrices:** `Scene::updateWorldMatricesParallel` / `updateWorldMatricesSerial` /
  `buildTopologicalLevels` / `computeNodeWorldMatrix` / `dirtyNodesReachGeometry` ported over
  structure-of-arrays entity slots; only the input arrays change. Topological levels are rebuilt
  only on a hierarchy change. `setParent(e, p, keepWorld)` gives `propSet {parent}` its
  world-preserving semantics; cycles are refused as `compose`'s `cycles()` does.
- **Instances:** one per (entity with a mesh, non-empty submesh, GPU-instancing copy), holding
  entity, mesh, submesh, prim slot, material slot, visibility. Created and destroyed with their
  entity or binding, never re-derived wholesale. This keeps the renderer invariant "RenderNodes are
  derived": they are derived from entities, incrementally, and never hand-edited. The invariant's
  wording changes in the first commit that makes retained reachable (P3a1, after D10), not later.
- **Hiding** keeps the slot, as today: a null TLAS reference, left out of the raster lists.
- **Pending** is a second inactive state, for an instance whose group is not yet resident: the same
  exclusions as a hidden instance (null TLAS reference, no raster bucket entry, no emissive entry, not
  selectable or pickable). Activation is one revision bump that both renderers observe
  (`drawListChanged`), so the path tracer and the rasterizer never show different scenes.

### The sync and the frame contract

One ordered sync per frame (Hydra's order: textures before materials before geometry; Cycles':
offsets, then BLAS, then TLAS). It spans the two callbacks that host today's steps:
- **`GltfRenderer::onUIRender`, frame top** (where `applyPendingTextureRebuild`,
  `applyPendingTextureTailSync` and `applyPendingSamplerUpdate` sit today, on purpose before any
  `ImGui::Image` is recorded): step 1 and the CPU half of step 3 (images created, descriptors
  written). In retained sessions those three legacy calls are bypassed; `renderUI` is gated off in
  stream sessions anyway (P0b).
- **`GltfRenderer::onRender`** (where `applyPendingSceneEdits`, `reconcileAnimationGpuState` and
  `updateSceneChanges` sit today): steps 2 and 4–11, recorded into the frame command buffer. In
  retained sessions those three are bypassed.

Two existing rules do not move: `snapshotPrevPositions` runs before any vertex writer, and
`updateInteractivityGraphs` (legacy only) before the DLSS instance-motion snapshot.

1. **Retire.** Slots and resources whose frame has come are released; freed texture descriptors are
   rewritten to the default image.
2. **Allocate.** New slots; each new instance slot's `prevRenderNodeObjectToWorld` and each new
   prim's previous positions are initialised to the current values, so DLSS sees zero motion, not
   another object's.
3. **Textures and samplers.** Images created, descriptors written for new slots only
   (`writeTextureDescriptorRange`).
4. **Materials and spans.** A material is written only once every texture it references has its
   descriptor written. The gate is per material, replacing `updateSceneChanges`' global early return
   on `texturesChanged`.
5. **Geometry.** Allocations and uploads (chunked) for new meshes and replaced index ranges.
6. **Host vertex uploads** (`applyPendingSceneEdits` logic, keyed by `MeshId`; `uploadRuns` kept).
7. **Animation.** World matrices, morph then skin dispatch.
8. **BLAS.** Builds for new or rebuilt prims, batched refits for written ones, recorded into the
   frame command buffer with a bounded scratch (see "Acceleration structures"). Never on
   `m_loadPipeline`: that removes the headless `drain()` stall and the mid-frame ordering bug of
   `updateSceneChanges_BlasRebuild` (a TLAS traced before its BLAS builds ran).
9. **Instances.** Render-node rows, TLAS rows (pending groups activated here when complete), lights,
   then the TLAS BUILD.
10. **Emissive table** when dirty (see "Lights and the emissive table"), under its own scope
    `emissive rebuild`.
11. **`flushSceneDescIfDirty`** on any address or count change.

**The contract.** `sync` returns `SyncResult{changed, drawListChanged, buffersChanged,
visibilityChanged, tlasHandleChanged, verticesWritten, featuresChanged, dlssReset}`.
- `changed` is OR'ed into `onRender`'s `changed` and feeds `resetFrame` (and with it the ObjectID
  image). **Any emitted GPU op implies `changed`**; the fake backend asserts this on every sync, not
  only in a property test.
- `drawListChanged | buffersChanged | visibilityChanged` → `Rasterizer::freeRecordCommandBuffer`.
- `featuresChanged` → `Resources::recomputeSceneFeatures` (see shader variants below).
- `dlssReset` → `notifyDlssContentReset`, only on scene replace. Additions need no global reset
  because of step 2: less ghosting than today, where every load resets DLSS through
  `onSceneInvalidated`.
- `reconcileAnimationGpuState` clears dirt selectively today; the retained sync consumes its change
  set exactly once, so the TLAS and emissive inputs come from its own record, never from flags a
  reconcile already cleared.

**Residency groups.** A structural batch (one `requestCompose` today, one structural apply later) is
one group. Its instances stay **pending** (see "Entities and instances") until every prim in the
group has its BLAS built and every texture it uses is resident; then its TLAS rows, raster bucket
entries and emissive entries appear in the same sync, never one without the others, so no frame
shows a half-dressed figure in either render path.
- **P3a–P4 (every structural change is a scene replace).** The host is unchanged and runs its
  `after` list right after `loadModel` returns, as today. So a retained scene replace is complete
  when `loadModel` returns: textures are decoded inside it as today (from `m_prefetched`), a variant
  miss is handled as today, and every BLAS is recorded into the next frame's command buffer, the
  same point at which today's `drain()` runs the enqueued builds. No group is pending after a
  replace; a P3a1 test asserts it.
- **From P5 (structural applies).** Textures may decode on a worker and a variant may compile
  asynchronously (D15), so a group can stay pending for frames. The host's `after` callbacks, and
  through them the `jobs` topic's `done`, then fire on the group's **resident** event, after its
  topics are published (see "Job-end semantics"). Everything else builds in the frame it is added;
  the P7 per-frame build budget is what would make builds themselves span frames.

**Shader variants under incremental edits.** A wear or an import that brings the first OMM, or (in
optimal mode) a new feature bit such as volume or transmission, changes the variant key mid-session,
and today's headless miss is an idle wait plus a synchronous compile on the render thread
(`PathTracer::prepareFrame`). The retained path adds two rules (decision D15):
- Feature bits are refcounted over materials bound to live instances, with
  `detectSceneFeatures`' promotion (scatter ⇒ volume ⇒ transmission). A removal never triggers a
  compile mid-session: the variant only grows until the scene is replaced, because a variant with
  more features compiled in renders fewer correctly.
- A group whose features the live variant lacks is held pending while the variant compiles
  asynchronously (the stream keeps running, unlike today's headless synchronous path, which exists
  only so a `--frames N` run renders before exiting). This is a **new mechanism**, not
  `PathTracer::startAsyncCompile`: that worker captures `Resources&` and runs
  `ensureShadersAndPipelines(resources)`, which reads live scene features, settings and macros, and
  `prepareFrame` idle-waits before it because a rebuild destroys live handles. Instead:
  1. On the app thread, the sync snapshots the variant key, the macro list and the feature set into
     an immutable `VariantCompileJob`.
  2. The worker only compiles Slang and creates pipelines into a new variant-cache entry. It never
     touches `Resources` and never destroys anything.
  3. The app thread installs the finished entry at frame top through `tryRestoreCachedVariant`, with
     no queue wait (nothing live is destroyed); the replaced pipelines go through the retire queue,
     and the held group activates.

  Today's synchronous path stays for `--frames N` runs and, through P4, for a scene replace. The
  hitch is measured in P3a2.

### Coexistence: `SceneGpuView` and the legacy backend

- `SceneGpuView` is the only thing `PathTracer`, `Rasterizer`, `Silhouette`, the pickers, DLSS
  snapshots and `fillShadowAndGround` read: `sceneDesc` address, TLAS handle, instance capacity and
  HWM, shaded-node lists with monotonic revisions (as `getShadedNodesRevision`, which
  `Rasterizer::updateSortedBlendNodes` relies on), draw records `{vertexBuffer, vertexOffset,
  indexBuffer, indexOffset, indexCount}`, prim centres, feature set, OMM presence, light info,
  bounds and their revision, and the last `SyncResult`. It also answers the gates that today ask
  `getScene()`: `hasContent()` (replacing `onRender`'s empty-scene gate and `hasValidScene`),
  `bounds()` with `boundsRevision`, `renderNodeCapacity()` (silhouette, pick ranges) and
  `memoryStats()` (the memory log line, `benchmarkMemorySamples`). Both paths share one set of
  buffers and one TLAS, which keeps the shared-resources invariant.
- **One backend owns GPU resources per session.** In a retained session `loadModel` builds only the
  CPU `nvvkgltf::Scene` and runs the "scene replaced" hook; `SceneVk`, `SceneRtx`, `AnimationVk` and
  `TransformComputeVk` are never created, and the legacy per-frame GPU paths (`updateSceneChanges`,
  `reconcileAnimationGpuState`, the `onUIRender` frame-top texture and sampler calls) are bypassed.
  `finalizeSceneSetup` is split into "scene replaced" and "content changed" hooks in P3a1 for this,
  not later. Without it every composition would build two full GPU copies of the scene.
- `sceneBackend` (`legacy` | `retained` | `auto`) applies to stream-host sessions only (see "New
  settings"). `auto` decides for the whole scene at each scene replace and logs why, naming the prop
  that forced legacy. Through P3b it takes legacy for content retained can't take yet: deformation
  until P3b, OMM until P3a2, `KHR_interactivity`, `KHR_animation_pointer`, `KHR_materials_variants`
  beyond the default, and glTF 2.1 external assets. Because each composition is a scene replace
  until P5, a backend switch (by `auto` or by the setting) is an ordinary scene replace: the outgoing
  backend is destroyed through the retire queue (which needs P0b's headless drain), then
  `Rasterizer::freeRecordCommandBuffer`, `notifyDlssContentReset` and a variant re-check. It never
  takes effect mid-sync.
- **From P4, FV sessions have no legacy backend** (the host speaks only handles and no FV session
  builds an `nvvkgltf::Scene`), so legacy stays one setting away for FV only until P4. Content
  retained can't take is imported degraded, each with one notice per prop (decision D23):
  `EXT_mesh_opacity_micromap` is supported by then (P3a2); `KHR_interactivity` and
  `KHR_animation_pointer` are dropped (first verify what today's FV compose keeps of them, since
  `SceneMerger` does not rebase them); `KHR_materials_variants` takes the default variant; glTF 2.1
  external assets keep whatever `fv::composer::readModelFile` does with them today (not verified for
  this plan; refused with a notice if they arrive unresolved).
- **The legacy-edit bridge (P3a–P3b).** While the host is unchanged it mutates the legacy CPU scene:
  `FvMaterials::write` and `baked` (`getMaterialForEdit` + `markMaterialDirty`,
  `importImageAsTexture`), `applyLightShown` and the sun (`getLightForEdit` + `markLightDirty`),
  `applyVisible` (`editor().updateVisibility`), `setNodeTransforms`, `queueVertexUpload`, and the IBMs
  through `scn->animation()`. The contract: the legacy `Scene` + `SceneEditor` stays the only CPU
  mutation API, and `RetainedScene` is derived from it. A one-way `LegacyDirtyBridge` reads
  `Scene::DirtyFlags` (nodes, materials, lights, visibility, textures, skins) and the pending vertex
  uploads once per frame, before any legacy consumer, translates them through the document-order
  import map into `RetainedScene` ops, and clears them. `updateNodeWorldMatrices` keeps running on the
  CPU mirror, as the source for the gizmo (`computeNodeWorldMatrix`) and the bridge. A GPU-free test
  checks that after every editor op on a fixture the bridged retained scene equals a fresh
  document-order import of the legacy model. The bridge goes with the v1 translation in P4.
- Windowed sessions and `--scenefile` stay legacy. That keeps the frozen editor, `undo_redo`,
  interactivity, external assets (their instance-set placement in `gltf_scene_external_assets.cpp`
  is legacy-only) and `tests/render/*.py` untouched, and the windowed first load keeps
  `TimelinePipeline`'s `poll()`. Retained never enqueues on `m_loadPipeline`.
- **Document-order import.** The importer can instantiate in `nvvkgltf::Scene`'s DFS render-node
  order and primitive order into fresh pools, so instance slot i is render node i and prim slot is
  `renderPrimID`. P3 uses it: the host's index-based calls translate almost by identity, and the
  legacy/retained A/B is pixel-comparable (same alpha-hash seeds, same light order) before any
  image gate is rebaselined.

### New settings

Every new value is registered once through `m_settings.add` in renderer.cpp with `Persist::eNo`, and
documented in developer.md (user-guide.md if user-facing) in the commit that adds it. Every
registered typed parameter is reachable at runtime through FV `params.set` (`exposedParameters`) and
MCP, so each one is either applied live with defined semantics or start-up only and filtered out of
`exposedParameters`, with a filtered-list test that extends B9's.

| Setting | Phase | Default | Runtime semantics |
| --- | --- | --- | --- |
| `sceneBackend` (`legacy` \| `retained` \| `auto`) | P3a1 | `auto` in stream-host sessions | Live through P3b: `callbackSuccess` asks the host for a recompose on the app thread, and the switch happens at that scene replace. Filtered out from P4, when FV has only retained. The harness can also pass `--sceneBackend` (it launches the renderer itself; the app has no way to pass extra arguments) |
| `tlasPolicy` (`build` \| `update`) | P0c | `build` | Live, read at each TLAS sync; `update` still forces a BUILD where an UPDATE would be invalid (see "TLAS") |
| `blasScratchBudgetMB` | P3a1 | 512, as `kBlasBuildMemoryBudget` | Live; a larger value regrows the scratch at the next batch, the old one freed at retire |
| `textureGraceMB` | P3a2 | est. 256 | Live; a decrease trims the grace list at the next retire |
| `residencyMinInstances` | P3a1 | est. 256 (P0a's counts decide) | Start-up only, filtered |
| `residencyRetireOnReplace` (debug) | P4 (end) | off | Live, applied at the next scene replace |
| `blasCompactStatic` | P7 | off until measured | Live; applies to BLASes built after the change |
| `blasRefitsBeforeRebuild` | P7 | 0 (off) | Live |
| `residencyBuildBudgetMB` (per frame) | P7 | off | Live, read each frame |
| `geometryArenaBlockMB` | P7 | est. 64–128 | Start-up only, filtered |

### What the end state replaces outright

For P6's deletions to be auditable:

| Today, on the FV path | End state |
| --- | --- |
| `fv::composer::compose`, `Placed`, `IndexRemapping`/`sizesOf`, `partOfNode`, `addSun` on the live path | Entity subtrees per prop; the sun an entity with `isSkySun`. `compose` kept as the export assembler |
| `FvHost::Impl::compose`, `Loaded::{nodeOf, sceneOf, meshOf, skinOf, primsOf, prebuilt}`, `FvMaterials::Placement`, `cameraRestore`/`frameIn` dance, `appliedParams.erase` re-sends | One structural apply per frame with handle maps (`fv_scene_map`); first-geometry framing only |
| `fv::build::buildGltf` / `Writer` on the live path; `f.fig->drain()` after compose | The figure feed; `buildGltf(forFile)` kept for export and as a test oracle |
| `GltfRenderer::loadModel(Model&&)` for FV; per-load side effects in `finalizeSceneSetup` | Store edits; `finalizeSceneSetup` split into "scene replaced" and "content changed" hooks |
| `SceneGpu::create/rebuild`, `SceneVk` geometry, `syncTextureTail`, `m_prefetched`/`m_retainedImages`, `ensureRenderNodeBuffer`; `SceneRtx` BLAS/TLAS; the `AnimationVk` monolith; `PrevPositionsVk`'s count-based reset | Residency on `GpuBackend`; `TextureStore`; slot-keyed deform tasks and prev positions |
| `Scene::createMissingTangentsForModel` at load | Tangents in the feed and importer, on workers |
| `renderPrimitivesOfMesh`, `vertexSetOwnersOfMesh`, `m_liveVertices`/`liveVerticesOf`, `VertexUpload.renderPrimID`, `editScene()` and `getModel()` in `src/fv_*` | `MeshId`-addressed edits; the mesh record is the live copy |
| `SkySun::syncFromMarkedLight`'s per-frame `findSkySunNode` scan | A `skySun` `LightId` set by the host |
| `detectSceneFeatures(model)` per material-dirty frame | Refcounted feature bits |
| `GltfRenderer::save` for `{scene:true}` | A fresh export model from host state |

Kept: `nvvkgltf::Scene`, `SceneEditor`, `undo_redo`, `SceneMerger` (with `eMergeAppend` and
`recreatePreservingTextures`, which the editor's merges and `addSceneFromFile` use to keep
textures), `SceneValidator`, `tinygltf_utils`, `MaterialCache`'s packing, `createImage` /
`materializeImage`, `ReuseKey`, `uploadRuns`, `TimelinePipeline`, every shader except the one-line
hole skip.

---

## GPU residency

### Geometry

- **Through P6: dedicated buffers per mesh stream, and per submesh index range.** One VMA buffer per
  attribute of a `MeshRecord` (or of a `DrawerGeometry`), and one u32 index buffer per submesh, as
  today's per-primitive index buffers. This is a small step from today: BDA pointers, BLAS inputs
  and raster binds at offset 0 are all trivially right, and a submesh's index range never needs a
  non-zero offset or `firstIndex`.
- **Draw records carry offsets from P1 anyway.** `Rasterizer::renderNodes` binds what the draw record
  says (vertex offset, index offset), so P7's arenas change no raster code. Forgetting the offset is
  the classic arena trap: raster draws the wrong geometry while RTX looks right. The oracle checks
  each draw's (buffer, offset) against the prim's allocation.
- **P7: arenas.** One `nvvk::BufferSubAllocator` for geometry, usage as
  `SceneVk::getBufferUsageFlags` plus `VERTEX | INDEX`, `minAlignment` 16, block size a setting
  (est. 64–128 MB), dedicated blocks for oversized streams; a second, storage-only, for deform base
  streams and previous positions. Offsets never move while a BLAS references them (Cycles' repacking
  would bring back whole-scene BLAS work); the scene defragments only when it empties. Mind the
  allocator's 32-bit offsets and `MAX_TOTAL_BLOCKS`. `GpuMemoryTracker` gains byte accounting for
  sub-allocations, and `frameProfileJson` adds `getReport`.
- **Every stream upload goes through `appendBufferChunked`** (src/staging_config.hpp), never a
  single `appendBuffer`. A figure wearing a strand hair at SubD 2 builds a buffer of about 400 MB
  (the `Writer` comment in gltf_build.cpp); no single stream has been measured near 256 MiB, but one
  that large would trip the staging assert.
- **BLAS input alignment** with sub-ranges: the vertex address must be aligned to the component size
  (4 for `R32G32B32_SFLOAT`), the index address to the index size (4 for u32), the instance buffer
  to 16, scratch to `minAccelerationStructureScratchOffsetAlignment`. `minAlignment` 16 covers the
  first three; the oracle asserts all four explicitly, so a later allocator change can't break them
  silently.

### Slots

- **Render nodes (instances), prims, materials, transforms:** persistent with holes, `IDPool`
  lowest-first. Their SSBOs (`GltfRenderNode[]`, `GltfRenderPrimitive[]`, `GltfShadeMaterial[]`,
  `RenderNodeGpuMapping`, `gpuInstLocalMatrices`, `prevRenderNodeObjectToWorld`, the selection
  bitmask `Resources::bSelectionBitMask`) are sized by **capacity**: a power of two at or above the
  HWM, grown ×2 with a copy, a deferred free of the old buffer and `m_sceneDescDirty`. This replaces
  `ensureRenderNodeBuffer`'s exact sizing and the bitmask's `vkQueueWaitIdle`.
- **A hole** is a null TLAS row (reference 0, mask 0, as the empty-scene dummy), a zeroed
  `GltfRenderNode`, no entry in any raster list or the emissive table, and a mapping the transform
  pass skips. That last part is a **shader change**. `RenderNodeGpuMapping::nodeID` is an `int`, so
  the sentinel is defined once as `static const int kInvalidRenderNodeMapping = -1;` in
  shaders/world_matrix_io.h.slang, the header C++ and Slang share; the residency code writes it into
  holes and `update_render_instances.comp.slang:main` gains
  `if(map.nodeID == kInvalidRenderNodeMapping) return;`. A gtest checks a hole's mapping row equals
  it. Without the skip, the pass
  would read `worldMatrices[map.nodeID]` out of bounds for a hole and rewrite its row from the
  mapping's `materialID`/`renderPrimID`. (A dummy in-bounds mapping would also work, harmlessly,
  since the pass preserves the null reference; the skip is clearer and cheaper.)
  `snapshot_prev_transforms.comp.slang` copies a hole's zeroed row, which is harmless.
  `canUseGpuTransformPath` compares capacities, and the dispatches run to the HWM.
- **Material slots** are indexed the same way, and `SceneRtx`'s `m_instanceFlagsCache` becomes
  per-material derived data (fixing the `updateInstanceFlagsCache` size-mismatch branch for good).

### Materials and the texture-info limit

- Each material owns one contiguous span of `textureInfos`, allocated by `IDPool` range allocation;
  entry 0 stays the "no texture" sentinel. Re-lowering a material with a different slot set retires
  its span and allocates a new one; no other material's span moves.
- This is new work, not an existing assumption: `MaterialUpdateResult` holds one span plus
  `topologyChanged`, and today `topologyChanged` makes the caller rebuild every material.
  `MaterialCache` gets a `convertOne(material, slotTable, spanAllocator)` entry; its 13 tests stay,
  plus span tests.
- **The uint16 limit** (65,535 entries; a dressed figure needs est. ~600). If a span can't be placed
  below 65,536, repack every span once (logged, one full material upload). If the repack still
  doesn't fit, a hard error and a notice; never a silent wrap. Widening to `uint32` changes
  `GltfShadeMaterial`'s pinned layout (`static_assert`s, `MAT_EXT_*` parity) and is deferred
  (decision D17).

### Textures

- **Slots:** `IDPool` below `m_maxTextures`; slot 0 the default image. A new texture writes one
  descriptor. A freed slot is rewritten to the default image and its image destroyed **only at
  retire**: `UPDATE_UNUSED_WHILE_PENDING` covers only descriptors pending command buffers don't use,
  and an in-flight frame may still sample this one. Samplers: the same over `m_maxSamplers`,
  refcounted through `nvvk::SamplerPool`; each `TextureRef` carries its `SamplerDesc`, which fixes
  `FvMaterials::baked` borrowing `m_at.samplers` from the next prop.
- **`TextureStore::acquire(key)`** tries, in order: resident by key; the grace list; `m_prefetched`
  (decoded on a worker by `prefetchImage`); a decode on a renderer-owned worker, with the texture
  resident before its group activates. A decoded prefetch nobody claims expires by age and bytes.
  This absorbs today's tail-sync defect (`SceneVk::syncTextureTail` decodes with `loadImage` on the
  app thread, ignores `m_prefetched`, and `m_prefetched` is emptied only in `createTextureImages`).
- **Colour space is explicit** per `TextureRef`: from the `TextureRequest` for figures, from
  `findSrgbImages`' rule at import. A prefetch must use the same rule or the image decodes twice; a
  test checks it.
- **Caches over texture slots.** `UiThumbnailCache` is keyed by `VkImageView`
  (`thumbnailForTexture` / `thumbnailForImage` only translate an index to a view), and a reused slot
  gets a new view; the only risk is a recycled view handle after a retire. It is reached only through
  `renderUI`, which P0b gates off in stream sessions. No other cache keys on texture slots.

### Lights and the emissive table

- **Lights stay dense** (the raster and light-pick code loop `0..numLights`): repacked when the set
  changes, patched by index on edits as `SceneVk::uploadLights` does, ordered by `LightId` slot for
  determinism. `sunLightIndex` and `shadowLightIndex` are looked up from handles;
  `fillShadowAndGround` reads light records, not `model.lights`. IES profiles are rebuilt when the
  IES set changes (`loadIesProfiles` logic).
- **The emissive table stays derived and rebuilt wholesale** (Vose alias build from
  `uploadEmissiveTriangles`, tested in `tests/test_alias_table.cpp`). It is rebuilt in the same frame
  as any change to the emitter set, an emitter's material, visibility or transform, **or any slot
  free or reuse**, so an entry can never name a renumbered slot (biased NEE, not just noise).
- **The fix for dials is the weights, not what the shader reads.** The shader already reads live
  geometry through the references; only the per-triangle areas behind the alias weights come from
  build-time accessor positions. The rebuild computes areas from the mesh record's current
  positions. An emitter mesh's `contentRev` also triggers it, **debounced**: one rebuild when its
  uploads stop (dial release, drape settle), so a dial or dForce frame never pays an
  O(emissive triangles) CPU rebuild and upload; the weights lag during the drag by design. Today's
  dial path never rebuilds the table (`SceneVk::syncFromScene` rebuilds only on materials, render-node
  syncs or `emissiveDirty`). The sync's `emissive rebuild` scope is among the steady-state timers,
  and its cost is measured on an emissive prop during a structural edit (P3a1, P5).

### Deferred destruction

- One `RetireQueue` of `{retireFrame, closure}` on the existing `DeferredFreeFunc` /
  `Application::submitResourceFree` wiring, generalising `destroyTlasResourcesDeferred` and
  `destroyBufferDeferred`. It covers buffers, images, BLAS/TLAS, scratch, sampler references,
  descriptor rewrites and slot ids. **It depends on P0b's headless drain:** without
  `freeResourcesQueue()` in `nvapp::Application::headlessRun`, nothing would ever retire in an FV
  session (no slot back to its pool, a high-water mark that only grows, freed descriptors never
  rewritten), while the fake passed. The fake's frame clock runs closures exactly as the fixed
  headless loop does, a frame cycle later, and a gtest checks that a retired slot is reused after N
  frames. In-place row rewrites need no deferral: they are copies in a
  later submission on the single queue, behind barriers, as render nodes are patched today.
- The retained path has no idle wait outside scene replace and teardown. The fake backend counts
  `waitIdle` calls and tests assert zero; from P5 that covers every structural edit.
- Deferred retirement raises peak memory during rapid add and remove by at most a frame cycle's
  worth (about 2–3 frames).

### Descriptors and addresses

`GltfScene` (`SceneVk::updateSceneDescBuffer`) is the only indirection shaders read, and every push
constant re-reads `sceneDesc().address`, so growing a table costs a descriptor rewrite and nothing
else. The path tracer pushes the TLAS every frame (`PathTracer::pushDescriptorSet`). The TLAS handle
changes only when capacity grows, which triggers the rasterizer's existing `m_recordedTlas`
re-record. `createDescriptorSets` and the set-0 layout are unchanged. A prim whose stream address
changes gets its `GltfRenderPrimitive` row rewritten and its BLAS **rebuilt**, because refit build
data captures addresses (`SceneRtx::m_blasBuildData`).

---

## Acceleration structures

**BLAS: one per prim, one geometry each.** The shader contract (`InstanceID()` = `renderPrimID`,
`GeometryIndex()` unused) stays, so no shader change. Merging per mesh is decision D14.

```
pending ──build──► built(flags) ──refit──► refit(n) ──(n ≥ K or pose settled)──► rebuild ─┐
   │                    └─(static, ALLOW_COMPACTION; P7)─► compact-query ─(next frame)─► compacted
   └── index-count change / address change ──► rebuild (new build data)
retired (deferred free) ◄── prim freed ◄──────────────────────────────────────────────────────┘
```

- **Flags per prim**, replacing `buildAccelerationStructures`' scene-wide
  `isAnimated = m_editable || hasAnimation`. Deformable prims: `PREFER_FAST_TRACE | ALLOW_UPDATE`,
  never compacted. Static imported prims: `ALLOW_UPDATE` until P7, then `ALLOW_COMPACTION`,
  compacted a frame later after the size readback, TLAS rows patched, original retired. A compacted
  BLAS that becomes a deform target is rebuilt with `ALLOW_UPDATE` first; a compacted BLAS is never
  refit (device lost). Today's compaction path records the TLAS against pre-compaction addresses and
  never calls `destroyNonCompactedBlas`.
- **Builds** use a fresh `nvvk::AccelerationStructureBuilder` per batch over only the new entries
  (the builder is stateful), recorded into the frame command buffer.
- **Scratch is bounded from P3a1.** A scene replace (every composition through P4, every scene
  open) builds every BLAS of the scene in one sync; with a unique scratch region per build, peak
  scratch would be the sum over a scene of hundreds of MB of geometry. Legacy caps it at
  `kBlasBuildMemoryBudget` (512 MB per pass, `GltfRenderer::buildAccelerationStructures`), and the
  nvvk builder supports a bounded, reused scratch (`AccelerationStructureBuilder::getScratchSize(
  hintMaxBudget)`, `cmdCreateBlas(scratchAddress, scratchSize, hintMaxBudget)`). Retained records
  the builds as batches over one fixed scratch of that size (setting `blasScratchBudgetMB`), with a
  barrier between batches that reuse it, all in the same frame command buffer. The same pool covers
  the largest update scratch of live updatable BLASes, grown with a deferred free. That also closes
  the latent overflow in `SceneRtx::updateBottomLevelAS`'s "too large" branch once BLASes are added
  after the first build. Spreading builds across frames is P7's per-frame budget.
- **OMM (P3a2):** per-prim `VkAccelerationStructureTrianglesOpacityMicromapKHR` in stable per-slot
  storage (one `unique_ptr` each). Today `m_ommGeometry` is assigned once to its final size before
  any `pNext` is taken, so nothing dangles; an incremental path that grew that vector would leave
  `triangles.pNext` dangling, which is why retained does not reuse it. OMM presence is a refcount for
  `wantOpacityMicromapShader`. Figures carry none; until P3a2 OMM content makes `auto` choose legacy.
- **Periodic rebuild** of refit-only deformers after K refits or once a pose settles, spread over
  frames (NVIDIA 2022: "consider rebuilding updated BLASes periodically… distribute rebuilds over
  frames"; improvements.md "Deforming BLASes are only ever refit"). P7, behind a setting, off until
  measured on a pose far from the load pose.

**TLAS.**
- **Capacity-sized.** The instance buffer and the AS are created for `capacity` instances (size
  query with `maxPrimitiveCount = capacity`), and each build uses `primitiveCount = HWM`. The handle
  is stable as props come and go. A minimum capacity (est. 256) replaces the empty-scene dummy: the
  buffer is never zero-sized, and HWM 0 builds an empty TLAS. Capacity is checked at init against
  `VkPhysicalDeviceAccelerationStructurePropertiesKHR::maxInstanceCount` (nothing queries it today),
  instance custom indices against 2^24, and the ObjectID's range against the instance count.
- **Always BUILD, never UPDATE, from P0c.** NVIDIA's "RTX Best Practices" (2019): "Build the TLAS
  rather than Update"; "Best Practices for Using NVIDIA RTX Ray Tracing (Updated)" (2022): "For TLAS,
  consider PREFER_FAST_TRACE and perform only rebuilds". Unreal rebuilds every frame. In P0c the
  change is two calls in fork-owned code: `SceneRtx::rebuildTopLevelAS` and
  `cmdUpdateTlasFromInstanceBuffer` call `cmdBuildAccelerationStructure` (the scratch is already sized
  for a build). It settles the open question of a reference changing under UPDATE, and corrects
  improvements.md's "the TLAS is updated rather than rebuilt: fine as is". `ALLOW_UPDATE` stays on
  the TLAS so `tlasPolicy=update` can fall back, and that fallback keeps its guard:
  `anyActiveStateChanged` stays, because an UPDATE cannot bring an inactive instance into the
  structure. Under `update`, a BUILD is forced whenever any row's reference changes (null to
  non-null, or one BLAS to another), when the HWM or `primitiveCount` differs from the last build,
  and when capacity grows. The fake backend's oracle asserts it (I20). Cost for FV scenes (hundreds to
  a few thousand instances): est. ≤ 0.1–0.3 ms per changed frame.
- **Measuring it.** The TLAS work of a drag is spread over three profiler sections today:
  `SyncTopLevelAS` (CPU sync), `GPU transform + TLAS update` (`updateSceneChanges`; the default,
  since `SceneGpu::useComputeTransformation` is on, so a prop drag lands here) and `AS update`
  (skinned and bone frames, mixed with the BLAS refits). P0a adds a frame section `TLAS build` around
  both `SceneRtx::rebuildTopLevelAS` and `SceneRtx::cmdUpdateTlasFromInstanceBuffer`, and adds it
  and `GPU transform + TLAS update` to `pipeline-baseline.py`'s `RASTER_DRAG_TIMERS` /
  `RTX_DRAG_TIMERS` in the same commit. The harness drags a dial and a bone, not a prop: P0a adds a
  prop drag to its `--drags` step, or the prop drag is driven by hand. The policy change is measured
  on all three drags before and after. *Measured 2026-10-27: in an FV session with a figure, a prop
  drag does not land in `GPU transform + TLAS update`. The host's edit takes the live-edit path
  (`Live edit reconcile` > `AS update`, the GPU transform dispatched from
  `reconcileAnimationGpuState`), and `GPU transform + TLAS update` ticked in none of the three
  drags; `TLAS build` sees all of them.*
- **Where the rows come from.** A BUILD reads the instance *buffer*, not the CPU vector, so switching
  the mode changes nothing about which transforms are traced. After a GPU-transform frame the buffer
  holds the compute pass's transforms; the CPU shadow `m_tlasInstances` is stale only for those rows,
  and today's rule keeps holding: before a CPU sync uploads rows, `mergeGpuStaleNodesIntoDirty`
  brings the CPU mirror current, so a wholesale upload can't snap a moved object back. Retained keeps
  the same rule as "transform authority": a row's transform is GPU-authoritative after a
  GPU-transform frame until a CPU write of that row, and every CPU write takes the transform from the
  reconciled world matrix. Reference, mask, flags and custom index are always CPU-written; the
  compute pass never touches them.
- Partitioned TLAS, cluster AS, position fetch and async-compute builds are item 12. TLAS row ops
  carry the owner prop, which a partitioned builder would use as its partition.

**The GPU cost of the wear frame.** Building every new BLAS of a big item in one frame is a
single-frame GPU spike: a strand hair is hundreds of MB of geometry (est. tens of ms of BLAS build;
nothing measured it). Today the same frame builds every BLAS in the scene, so this is no regression,
but nothing bounds it either. One-shot GPU work can't be measured with profiler frame sections:
`vk_gltf_list_timers` lists only timers in the frames being drawn and `vk_gltf_measure` samples
steady frames (and reports an error for a timer that doesn't run). So it goes through `[fv-time]`:
timestamp queries around the BLAS and TLAS commands, read back when the work completes (today in the
`TimelinePipeline` completion callback of `buildAccelerationStructures`' transient command buffers;
for retained, at the retire step of the frame that recorded them), reported with
`fv::timing::report("GPU BLAS build", ms)` and `"GPU TLAS build"`. P0a adds them for legacy, P3a1
for retained; the `drain load pipeline` wall scope stays as the CPU-visible bound. P5 measures them
per wear; P7's per-frame build budget (groups stay pending, the job ends later, the frame rate holds)
lands only if the measurement asks for it.

---

## Animation, skinning, morphs, tangents, motion

- **Deform tasks are slot-keyed.** The parallel indexing spans two classes:
  `AnimationVk::m_skinGpuData[i]` ↔ `AnimationSystem::m_skinTasks[i]` (and `m_morphGpuData` ↔ the
  morph primitive list). One registry keyed by drawer handle, with add and remove, replaces both
  sides. Each task holds
  base and output stream addresses, joint count and offsets into the packed
  `m_jointMatricesBuffer` / `m_normalMatricesBuffer` / `m_morphWeightsBuffer`. Those grow by capacity
  with a deferred free; a bounds failure is a hard error (today only an `assert`). A task's skip
  cache (`m_lastJointMatrices` / `m_lastMorphWeights`) is cleared whenever its outputs are
  allocated, or an output matching the cache would never be written. `dispatchAnimation`'s phases,
  barriers and `primitivesWritten` stay; `skinning.comp.slang` and `morph.comp.slang` are unchanged
  (BDA only). Rebuilding the packed `m_normalMatricesBuffer` layout makes a stride slip easy: it is
  read as `float3x3*` while the host writes `glm::mat3` (36 bytes), which the CPU-only parity oracle
  can't see. P3b adds a `static_assert` on the packed stride and a debug-build readback check, and the
  lavapipe test (D13), if taken, runs one skinning dispatch and compares it with
  `AnimationSystem::computeSkinning`.
- **Joints:** `inverse(world[meshEntity]) · world[joint] · IBM` from the retained CPU world
  matrices, which the reconcile brings current first (critic (2) settled that this is the same as
  the figure-feed report's convention). Figure IBMs stay `fv::build::inverseBindMatrices`.
  `setInverseBindMatrices` writes the `SkinRecord` only, with no Model buffer memcpy.
- **Imported clips:** a `ClipPlayer` port of `AnimationSystem`'s interpolation
  (`calculateInterpolationFactor`, `computeCubicInterpolation`, slerp) writes entity TRS and drawer
  weights. `AnimationControl` keeps one current clip, now a `ClipId`. `ui::animation::
  hasPlayableAnimation` (frozen `ui_*`) leaves the runtime path for a `SceneGpuView` clip query in
  P1.
- **Host uploads** address `MeshId`. For a deformable mesh the base streams are written and a
  reconcile requested; for a static one the streams are written and the BLAS refit (or promoted).
  `m_liveVertices` disappears: the mesh record *is* the live CPU copy and survives every structural
  change, so nothing has to be replayed.
- **Tangents follow dials (P3b; P4's entry gate).** Today tangents are made only by
  `createMissingTangentsForModel` at load (`tinygltf::utils::simpleCreateTangents`; one buffer named
  "tangents" for the whole model, one `TANGENT` accessor per vertex-set group, since primitives over
  the same attribute accessors share it; not appended to `buffers[0]` as improvements.md says);
  `VertexUpload` has none and skinning reads load-time `baseTangents`. Every composition refreshes
  them by accident.
  - Generated at mesh add with exactly `simpleCreateTangents`' algorithm over the union of the
    submeshes that need them (`createMissingTangentsForModel`'s grouping), because
    `fv::mat::strandRotation` assumes UV-derived per-triangle tangents. MikkTSpace would be a
    deliberate look change (decision D12).
  - On a `MeshChange`, recomputed on the **morph-flush pool** beside the normals, only for meshes
    whose materials need tangents, last write wins per mesh. A body or character dial moves every
    vertex of the body, so the one-ring of the changed vertices (through a per-mesh vertex→triangle
    adjacency built once) is the whole mesh on most dial steps; a full `simpleCreateTangents` costs
    6–24 ms per wear today, which on the app thread per step would break P3b's "`dial:` stays flat".
    The sparse path pays off for small changes (a dForce collision region, a local morph).
    `VertexUpload` gains tangents; `AnimationVk::updateBaseGeometry` updates base tangents. If the
    pool can't keep up, tangents are debounced to dial release and the drag uses the previous ones.
    Measured 2026-10-28: debounced (B73). A live edit keeps the mesh's tangents, and the frame loop
    makes them once it has been still for 100 ms (`FigureFeed::settleTangents`); a sync makes them
    at once.
  - A material change that adds a normal map or anisotropy to a mesh without tangents generates them
    then.
- **Previous positions** are per prim slot with a generation; a new or reused slot gets prev =
  current the frame it appears (replacing "count changed ⇒ destroy all", which misses reuse at a
  constant count).
- **dForce** (`DforceGpu`, the CPU solver) is unchanged; it reaches the scene as `MorphSet` channels,
  so as vertex uploads.
- **The CPU skin and morph fallback** (`SceneGpu::useComputeAnimation` false) is fixed on legacy in
  P0c and not carried to retained (decision D11).
- `KHR_animation_pointer` and `KHR_interactivity` stay legacy-only: `auto` falls back through P3b,
  and from P4 the importer drops them with a notice (D23).

---

## Feeds: figures, imported models, export

### The figure feed (no `buildGltf` on the live path)

Two halves, both Vulkan-free, on the app thread. `figure/feed/` (links only `fv_figure`, so
`fv_parity` can time it) translates the `SceneGraph` into mesh and material payloads;
`src/fv_figure_feed.{hpp,cpp}` (host side) applies them to the store. It translates one way, figure
truth to render truth, and **diffs against its own record of what it has fed**. The graph is
append-only, so anything past the fed counts is new, a newly `removed` node is a removal, and a
changed per-mesh `hiddenPolys` revision (or hash) is an index update. The figure library needs no
event API; `Figure::Changes` stays `{nodes, meshes, rebound}`.

| `fv::SceneGraph` | becomes |
| --- | --- |
| node i (not `removed`): TRS, `visible`, parent | `EntityId`; the figure root keeps ×`kCentimetre` |
| `Mesh` m with `BuiltMesh` | `MeshRecord`: positions (cm), normals, UV with the `texturesFlipped` flip, u16 joints widened, weights from `mesh::SkinOutput`; submeshes from `mesh::drawnTriangles` groups; bounds and tangents computed here |
| a group with no triangles | a submesh with no prim and no instance; it gains them if it fills |
| `Mesh::materials[group.materialIndex]` | that submesh's `MaterialId`, one record per scene material so `m:i` is stable |
| `Material` mi | `MaterialRecord` with payload `mat::toGltf(mat::lower(...))`; textures through `mat::requestKey` → `Loaded::images` → `TextureStore` |
| skinned mesh | `SkinRecord` (IBMs from `build::inverseBindMatrices`) + binding to the bone entities |
| DAZ instance (one mesh, several nodes) | one shared static `MeshRecord`, several instances (never skinned, per `buildGltf`'s comment) |

- **One lowering-context helper** shared by the feed, `build::textureRequests`, `buildGltf` (export)
  and `FvMaterials`. It computes `LowerOptions` (tear film, iris discs, ribbon double-sidedness),
  `walkThroughMaterials`, emitter area, `metresPerUv` and strand votes (`measureStrands`, cached in
  `g_strands`/`g_welds`), cached per mesh and material revision. Today three call sites build
  `LowerOptions` differently and ribbon double-sidedness is set in two places. It also skips
  removed meshes everywhere, including in `walkThroughMaterials`, which today counts a taken-off
  item's meshes as bounding (the item is erased from `items`, its meshes stay), so a material shared
  with it can flip from walk-through to bounding (inferred).
- **The drain trap disappears by design.** Uploads read the current `BuiltMesh`, TRS and IBMs, which
  are absolute values, so applying a change twice gives the same bytes. The host never drains after a
  structural apply; the feed runs before `pump()`/apply in `onUpdate`, so the bounds checks that
  dropped changes for not-yet-fed meshes go away. A per-mesh "uploaded revision" makes a lost change
  detectable in tests.
- **Bounds** are recomputed lazily per `contentRev`, so they follow dials (today they are build-time
  accessor min/max).
- `checkFeed`, a port of `fv::build::checkBuild` (figure/gltf/gltf_check.hpp), asserts the fed
  streams and indices equal `BuiltMesh` and `drawnTriangles` byte for byte, and that IBMs and bounds
  match.

### Imported models

- `fv::composer::readModelFile` stays the file reader: tinygltf/tinyobj, meshopt, the per-file
  "Default" material, a synthesised scene, absolute URIs.
- `src/scene_import_gltf.*` turns the Model into an `ImportPackage` (pure CPU: node tree with source
  indices and names, meshes, material payloads, texture table, skins, clips, lights, cameras) on the
  worker; the app thread instantiates it under a prop. Rules: tangents generated **first**, before
  primitive dedup, as `parseScene` does (the dedup key then includes the generated `TANGENT`
  accessor, which import parity needs); primitive dedup by accessor key (`Scene::primitiveKey`);
  material groups sharing accessors become one mesh with submeshes (the vertex-set rule);
  `KHR_node_visibility`, `KHR_lights_punctual` with `extras.radius` and the sky-sun marker
  (`gltf_environment_sky::findSkySunNode`, once at import), `EXT_mesh_gpu_instancing`, morph
  targets, clips, `EXT_lights_ies`, `EXT_mesh_opacity_micromap` (P3a2); `KHR_materials_variants`
  default only; `KHR_interactivity` and `KHR_animation_pointer` dropped with one notice per prop
  (D23). One importer test per such extension: it imports, logs, and keeps the base content.
- Default names are local to the package (`Node-i` with the source index), which fixes labels that
  changed with prop order (`setSceneElementsDefaultNames` writes composed indices today; P0c fixes
  the FV labels in `FvView::describeModel` without touching it, B16).
- No auto camera, and no writes into the source model (unlike `parseScene`'s side effects).
- The importer copies streams out of the Model and keeps no `tinygltf::Primitive*`. The raw
  `RenderPrimitive::pPrimitive` pointers that dangle if `model.meshes` grows without a re-parse stay
  a legacy-only hazard (marked, not fixed: the frozen editor).
- Duplicated model props share meshes and textures (one BLAS for a static mesh) and copy materials.

### Export

- `{scene:true}` export always builds a **fresh** model; the live state is never touched. The
  composer (`fv::composer::compose`, `SceneMerger::mergeUnder`, `packForGlb`) stays as the export
  assembler over per-prop export models. **What the scene export is for** is decision D21. Today it
  writes the live renderer glTF (FV extensions, the renderer skin, cooked texture URIs).
  `BuildOptions::forFile` lowers for other tools instead (plain PBR skin, MASK cutouts, no renderer
  extensions), and its textures are PNGs that `finishGlb` composes on a worker, which takes seconds,
  not 40 ms. Recommended: renderer-faithful, as today, so the only content changes are the intended
  fixes (B1, B12–B14). Then:
  - figures: `buildGltf` with the **same** `BuildOptions` as the live build (`forFile = false`),
    over the live `BuiltMesh`, so dialled vertices and dialled IBMs agree (today's export pairs live
    IBMs with build-time vertices). Its texture resolver reads FvMaterials' resolved textures
    (`m_textures`), not the library's `find`, or baked edit textures would be dropped. It runs on the
    **app thread** inside the export job's scope (est. 38–40 ms per figure with hair), or reads an
    immutable snapshot taken there. Never on a worker: `MorphSet::setMany` mutates `BuiltMesh` in place
    on the app thread (`FvHost::Impl::applyPendingMorphs`), and today only compose runs `buildGltf` on
    `std::async`, while the app thread blocks in `buildGltf wait`. A test checks that a `morph.set`
    queued during an export doesn't change the exported bytes. If D21 picks `forFile`, the export
    runs as a job (the app already awaits `answer.job`) and costs seconds;
  - models: the source package plus the live material records, every field, sheen included;
  - cameras from `CameraProp` (current lens; today a lens edit leaves `yfov` stale), lights from
    `LightProp` at their real intensity, hidden ones marked by `KHR_node_visibility`;
  - no taken-off items, no host sun, `writeEnvironmentSky` on the export model;
  - `KHR_animation_pointer` paths, `KHR_interactivity` graphs and the root `KHR_materials_variants`
    list, which `SceneMerger` does not rebase, are stripped with a notice (B58), consistent with
    D23; the export test asserts it;
  - image sizes from `TextureRecord`, not from `syncTinyGltfImageDimensionsFromLoadedImages`.
  - A GPU-free test diffs the new export's JSON against today's on an unedited scene; only the fields
    the listed fixes change may differ.
- The figure-alone export keeps `fv::build::prepareGlb` / `finishGlb`. `buildGltf` is now the one
  producer of figure glTF, and `checkFeed` against `checkBuild` on the same scene keeps it equal to
  the feed.
- The windowed `GltfRenderer::save` is **unchanged**: it is the frozen editor's File > Save, which
  writes the current view into the live cameras and updates the live asset version and
  `extensionsUsed` on purpose. FV gets its own entry: P0c adds `GltfRenderer::exportSceneCopy(path,
  edit)` (copy the model, apply the hook, save the copy) for `FvHost::Impl::exportGlb`, and P1
  replaces that with the fresh export.

---

## Every consumer keyed on glTF indices

| Consumer (file:symbol) | Today | Gets instead | Phase |
| --- | --- | --- | --- |
| Legacy-scene gates: `onRender`'s empty-scene return, `hasValidScene`, `pickAt`, `updateGizmoAttachment`, `silhouette`, `aerialPerspectiveEyeAltitudeKm`, `sceneBounds`, path-tracer bounds, the rasterizer's `getScene() == nullptr` checks, the memory log line, `benchmarkMemorySamples` | `getScene()->valid()` and legacy accessors | `SceneGpuView::hasContent()`, `bounds()`, `renderNodeCapacity()`, `memoryStats()`; every site in the P1 inventory with a disposition; a debug check flags unlisted legacy accessors in retained sessions | P1 / P4 |
| Selection: `GltfRenderer::selectSceneNodeFromScript`, `selectedNodeIndex`, `SceneSelection` and its event callback | glTF node; the callback installed per frame inside `renderUI` | `selectEntity(EntityId)`; `selectedRenderNodes` filled from the entity subtree's instance slots whenever instances change. The callback installed once in `onAttach` (P0b). `SceneSelection` stays for the editor | P0b / P4 |
| Silhouette: `selectedRenderNodes`, `updateSelectionBitMask` | render-node index | the same instance slots; capacity-sized bitmask, deferred growth | P3a |
| Click pick: `applyClickPickResult` → `m_pickObserver` → `FvView::notePick`; `updateSelectionFromPick` when the observer declines (misses, `pick == "mesh"`) | `refNodeID`; `materialID - PropNodes::materials`; `SceneSelection`, the Scene Browser's `focusOnSelection` | `InstancePick{slot, gen, entity, submesh, MaterialId}`, dropped if the slot retired or was reused since; owner tag → (prop, node, `m:i`). `RayPicker` has no alpha test (kept). `focusOnSelection` behind a hook only windowed sessions set (P0b) | P0b / P4 |
| Hover: `updateHoverState`, `HoverPicker` | render node → glTF node | Off in retained (FV never hovers: it needs an ImGui hover); legacy unchanged | P3a |
| Gizmo: `GizmoHooks::attach/edit(int)`, `updateGizmoAttachment` (`editor().getNode`, `computeNodeWorldMatrix`) | glTF node | `EntityId`; TRS and parent world from retained. Drawing (`gizmo_*`) unchanged | P4 |
| `FvView::PropNodes{root, gltfOf, materials, materialCount}`, `m_where`, `locate`, `propOfRoot`, `describeFigure`, `describeModel` | composed ranges, the composed model | `rootEntity`, `entityOf[topicNode]`, `vector<MaterialId>`; `m_where` keyed by `EntityId`; `describeModel` over the package's source tables; `describeFigure` skips removed nodes (P0c) | P4 |
| `FvMaterials` (`Placement`, `attach`, `attachModel`, `write`, `writeModel`, `baked`, `modelItem`) | `getMaterialForEdit(m_at.materials + i)`, `importImageAsTexture`, `m_at.samplers` | per-prop `vector<MaterialId>`; `setMaterial(MaterialId, payload)` (flags, buckets, features follow); `TextureStore::acquire` + a table entry with the declared sampler; originals from the package; lowered once per material revision. P5 adds `extend(newMaterialIds)` for a wear without an attach | P4 / P5 |
| `FvHost::Impl` (`Loaded::nodeOf/sceneOf/meshOf/skinOf/primsOf`, `sunNode/sunLight`, `applyVisible`, `applyLightShown`, `applySun`, `showItem`, `boneAt`) | glTF indices, render-prim ids | handle maps in a testable `fv_scene_map` (bone → skin instances precomputed, replacing `markSkinsBelowRtxDirty`'s O(nodes + Σjoints) walk) | P4 |
| `mcp_scene.cpp` (`rebuildIds`, `fvIdOf`, ops, `vk_gltf_edit`, `vk_gltf_add_scene`) | fvId → glTF indices | Edit tools refused whenever the active backend is retained, from P3a1, with an error naming the backend (they would mutate the CPU mirror only); deleted in P6 (D3). The edit-latency trace is fed only by `vk_gltf_edit` (`GltfRenderer::traceEdit`, `FrameStream::traceNextFrame`, the sink in main.cpp, latency_trace.hpp): deleted with the tools, unless D3 keeps it for a reason recorded there. The harness uses only `mcp_timing` | P0b refuse add; P3a1 refuse edits; P6 |
| Sky sun: `SkySun::syncFromMarkedLight` → `findSkySunNode` per frame | model node extras | a `skySun` `LightId` set by the host | P4 (flag on the record in P3a) |
| `fillShadowAndGround`, `aerialPerspectiveEyeAltitudeKm`, path-tracer bounds radius | `model.lights`, `getSceneBounds` | light records; retained bounds | P3a |
| Cameras: `parseScene` / `createSceneCamera`, `addSceneCamerasToWidget`, `setSceneCameras` in `save` | model nodes, every load and save | FV: export and look-through only; no widget push on incremental change; first-geometry framing kept | P1 (export), P5 |
| Bounds and auto ground: `getSceneBounds`, `getRenderNodeBbox`, `visibleSceneBounds` (`frameCamera`), `infinitePlaneDistance` set in `finalizeSceneSetup` | build-time accessor bounds | union of visible instances' world boxes over live base bounds (morphed, unskinned, as today); `boundsChanged` on structural deltas. The host stays the only writer of `infinitePlaneDistance` and `ptFireflyClamp` in host sessions: retained exposes `autoGroundHeight()` with `boundsRevision` and a clamp recalibration result, and the host re-sends just those two keys through its params path on a revision change (D6). `finalizeSceneSetup`'s writes stay for windowed and `--scenefile` sessions | P3a / P5 |
| Feature detection: `recomputeSceneFeatures` → `detectSceneFeatures(model)` | `model.materials` | refcounted bits over live instances; oracle equality with `detectSceneFeatures(export)` | P3a |
| Shader variants: `makeVariantKey`, `appendPathTracerOptimalMacros`, `wantOpacityMicromapShader` | as above | unchanged code; the `VariantCompileJob` for incremental edits (D15) | P3a2 |
| TLAS flags: `m_instanceFlagsCache[materialID]`, `updateInstanceFlagsCache` | glTF material | derived on the material record; a flag change rewrites that material's instance rows | P3a |
| Raster: `getShadedNodes`, `computeMaterialBucketKey`, `getRenderPrimCenterObj`, `Rasterizer::renderNodes` | glTF material and prim, offset 0 | retained bucket lists with monotonic revisions; draw records with offsets | P1 / P3a |
| `TransformComputeVk` (`createGpuBuffers`, `ensureGpuBuffersMatchScene`) | node count, order, parents | transform slots, capacity-sized; parents and order patched per structural delta; hole skip | P3a |
| DLSS: `cmdSnapshotPrevObjectToWorld`, `PrevPositionsVk` | render node, prim | slots, initialised on allocation | P3b |
| Emissive: `EmissiveTriangle{renderNodeID, renderPrimID}` | dense ids | slots; rebuilt on any slot change | P3a |
| Clips: `AnimationControl::currentAnimation`, `animationTopic`, `anim.select`, `partOfNode`, the clip restore in `compose` | composed animation index | stable `ClipId`; owner from the record; no restore needed | P4 |
| `ui::animation::hasPlayableAnimation` in `updateAnimation` | `nvvkgltf::Scene` | a `SceneGpuView` clip query in renderer.cpp | P1 |
| Frozen panels in `--stream` (`m_sceneBrowser`, `m_inspector`, `UiThumbnailCache`) | `nvvkgltf::Scene`, image views | gated off in stream sessions | P0b |
| `FvHost::Impl::exportGlb` `{scene:true}` → `GltfRenderer::save` / `Scene::save` | the live model | `GltfRenderer::exportSceneCopy` on a copy (P0c), then a fresh model from host state (P1). `GltfRenderer::save` itself unchanged for the windowed editor | P0c / P1 |
| `exposedParameters` (`scenefile`, `savefile`); `vk_gltf_add_scene` | replace or append behind `FvHost` | refused while `FvHost` is attached; start-up-only new settings filtered the same way | P0b |
| `m_undoStack`, `sceneGeneration` | editor | legacy only; handles carry generations for FV | — |
| Interactivity, `KHR_animation_pointer`, external assets | glTF | legacy through P3b (`auto` falls back, naming the prop); from P4 imported degraded with a notice (D23) | P4 |

---

## Protocol and app

**Stays identical.**
- Every command and topic shape (`fv_host.hpp`, `fv_view.hpp`); `scene` stays a full snapshot from
  `publishScene`.
- `p:N` (reset by `scene.clear`), `i:N`, `m:i`, topic node and mesh ids: scene-graph indices for
  figures, source indices for models (through the package's import map). The feed never renumbers.
- `.fvscene` (it holds no glTF index), `scene.state` / `scene.restore`.
- **Job-end semantics.** A `load`, `wear`, figure `prop.duplicate` or `scene.restore` job ends only
  after the structural apply ran, its residency group is resident, no morph flush
  (`FvHost::Impl::applyPendingMorphs`' `MorphSet` pool work) or add-on work (`addonsPending`) for the
  prop is pending and their results have been fed, and the prop's `nodes/`, `materials/`,
  `wardrobe/`, `pose/` and `morphs/` snapshots were published (`after` last, as today).
  `history.svelte.ts:loadLike`'s `settle(400)` diff therefore still sees a consistent result. Today
  the compose before job end hides a pending flush; P5's no-compose wear removes that cover, so P5's
  job-end ordering test mocks a slow flush. Through P4 the `after` list runs when `loadModel`
  returns, which the synchronous scene replace makes equivalent (see "Residency groups").
- No `scene` **patch** carrying `props` during loads, or `edits.ts:eventEditsScene` marks the scene
  unsaved and autosave fires (app-side risk 4). Snapshots go only to props that changed.

**Improves.**
- Wear, add, remove, reparent, reorder and duplicate stop stalling; scene open stops composing per
  `prop.set {parent}`.
- **Stable clip ids:** session-unique numbers, never reused, with `order` giving display order
  (decision D4). `AnimationPanel.svelte` (`Number(id)`, `c.id === anim.current`) works unchanged.
- Node and bone selection survive structural edits elsewhere (D5); the clip doesn't restart; no
  camera jump (first-geometry framing kept, which `pipeline-baseline.py` relies on); other props'
  topics are left alone.
- Model material edits persist in the record and export; the scene export matches the screen and no
  longer breaks the sun.
- Undo of take-off and of a removed figure stays a re-wear and a reload, as today, minus the
  composition; textures come back from the grace list. Instant undo of take-off needs a
  figure-library un-remove (`Figure::restoreItem`, re-adding followers and channels), a
  `wardrobe.restore` command and content-keyed parking: out of scope here, the hook for item 6.

**What the app must change.**
1. `src/lib/native/props.ts:PROTOCOL` 8 → 9 (renderer `src/fv_protocol.cpp:kProtocolVersion`).
   Renderer and app ship together in P4: the app's check is `this.protocol < PROTOCOL`
   (`native.svelte.ts`), so an older app silently accepts a protocol-9 renderer.
2. Two callers read `anim?.clips?.[String(anim.current ?? 0)]`: `src/lib/actions.ts:exportSequence`
   and `src/components/ExportDialog.svelte`. With ids that are never reused, clip `0` may not exist.
   Both move to a shared `currentClip(anim)` helper that falls back to the first clip by `order`,
   with vitest cases for both callers. *Done 2026-10-27, ahead of protocol 9 (it changes nothing
   while ids are composed indices): `src/lib/sequence.ts:currentClip`, `test/sequence.test.ts`.* The renderer publishes `current: null` when there are no
   clips (today `ctrl.currentAnimation`, 0 by default).
3. `scripts/baseline-report.py` and `baseline-gate.py`: new keys (see "Measurements"), in the same
   change as the renderer scopes.
4. A `pnpm renderer:test` script that configures `-DBUILD_TESTING=ON` in its own build directory and
   runs `ctest` (today `native/setup.ps1` builds no tests) (decision D20, in P0a).
5. Optional, after measurement: shorten `history.svelte.ts`'s `settle(400)` / `settle(300)` and
   `itemByRel` waits. They are timing guesses; faster work only makes them safer.

`sceneActions.ts:removeSelected`'s "Ctrl+Z brings it back, loading it again" text stays true: undo of
remove still reloads.

**Structural edits during a sequence export.** `exportSequence` pauses, seeks and resumes over many
frames. Today a structural edit mid-export resets the clip (the compose's `ctrl.reset`), which breaks
the export; after P5 it no longer does, so later frames simply show the edit. Decision D19: block
structural commands while a sequence export runs (recommended; one flag in the app), or accept that
frames show edits. Either way a vitest case pins it.

---

## The phases

Every phase keeps both render paths and every renderer invariant; where the plan changes an
invariant's wording, the owner decides first (D10) and the commit that changes the behaviour changes
the text. Legacy stays one setting away for FV sessions until P4; from P4 FV runs retained only and
content retained can't take is imported degraded with a notice (D23). Windowed sessions and
`--scenefile` stay legacy throughout. Every phase relinks the exe (`pnpm renderer:build`), runs
`pnpm renderer:test` (from P0a) and the app's vitest, and updates the docs it invalidates in the
same change. Each phase's entry names the owner decisions it builds on. Per daz-viewer CLAUDE.md:
unit tests always; the user checks the result by eye; renders, render tests, the harness and A/B
builds only on request, except timing and numbers, which the user can't see by eye (asked for in one
line when longer than a few minutes).

### P0: rebaseline and seal the edges (L *est.*, three shippable parts)

P0 lands many changes, and several of them move the numbers being baselined (the `renderUI` gate,
the prefetch claim, the TLAS policy). So the baseline comes first, on a build with only scopes added,
and P0b and P0c are each re-measured narrowly against it.

#### P0a: measurement first (M *est.*)

- **Entry:** D8 and D20 signed off.
- **Work:**
  - `pnpm renderer:test` (D20): configures `-DBUILD_TESTING=ON` and runs `ctest`. From here it is
    part of every phase's exit. *Done 2026-10-27, in the renderer's own build tree (a second tree
    would download and configure everything again). Since then it configures only the first time
    and runs the test executables directly, split by suite into processes side by side: about 12 s
    with nothing to rebuild, where CTest's process per test took 35 s for the tests alone.*
  - A depth-0 `fv::timing` scope `drain load pipeline` around `m_loadPipeline.drain()` when it holds
    work, read by baseline-report as `gpuBuildWaitMs` (the first such block after a `compose` block).
    *Done 2026-10-27.*
  - `[fv-time]` GPU times of the load-time builds: timestamp queries around the BLAS passes and the
    TLAS build in `GltfRenderer::buildAccelerationStructures`' transient command buffers, read back in
    the `TimelinePipeline` completion callback, reported as `GPU BLAS build` and `GPU TLAS build`
    (see "The GPU cost of the wear frame"; profiler frame sections can't see one-shot work).
    *Done 2026-10-27 (renderer fc7a201), to three decimals; baseline-report reads them as
    `gpuBlasMs` / `gpuTlasMs`.*
  - A profiler frame section `TLAS build` around `SceneRtx::rebuildTopLevelAS` and
    `SceneRtx::cmdUpdateTlasFromInstanceBuffer`; it and `GPU transform + TLAS update` join
    `pipeline-baseline.py`'s `RASTER_DRAG_TIMERS` / `RTX_DRAG_TIMERS`, and a prop drag joins its
    `--drags` step (or is driven by hand), in the same commit.
    *Done 2026-10-27 (renderer a9e2a17, with `tlasPolicy`): the section is every per-frame TLAS sync,
    nested in whichever of the three sections ran it; the harness's prop drag adds a model prop
    (SheenChair.glb), drags it with `prop.set` and removes it.*
  - A counts line per compose, `[fv-time] scene counts:` render nodes, TLAS instances, BLASes, render
    primitives, materials, texture-info entries, textures, samplers and BLAS scratch bytes. The
    capacity minimum (est. 256) and the uint16 headroom claim (est. ~600 texture infos per dressed
    figure) are then checked against these numbers.
    *Line done 2026-10-27 (renderer 0d31015), inside the compose that loaded the scene;
    baseline-report reads the last compose's as `scene.*` rows. The numbers wait for the rebaseline.*
  - `baseline-report.py`'s new keys and `scope_blocks` special cases (see "Measurements"), with a
    fixture-log test of an interleaved worker wear; an `fv::timing` capture-sink test helper that
    installs a sink and clears the global sink and `g_accum` accumulators on exit.
  - The rebaseline, asked for in one line: "harness run on the harness scene
    (`samples/nativeTest.fvscene`: Mirel, the G9 add-ons, the SITB outfit, the strand-hair bob),
    est. 15–20 min; it gives every phase its before numbers." Meanwhile `fv_parity
    cases/native_test.json` (GPU-free, seconds). Results and counts go into improvements.md with
    date and scene.
- **Tests:** the baseline-report fixture test; the capture-sink helper's self-test.
- **By eye:** none; nothing visible changes.
- **Exit:** `pnpm renderer:test` green; baseline and counts recorded; the load-time GPU build time
  known.

#### P0b: guard rails (M *est.*)

- **Entry:** P0a; D1, D3 and D22 signed off.
- **Work:**
  - **The headless free queue (D22, B53).** In `nvapp::Application::headlessRun`, call
    `freeResourcesQueue()` right after `waitForFrameCompletion()`, mirroring the windowed loop. A
    small nvpro_core2 change: recorded under the fork's nvpro_core2 divergence in fork-boundary.md
    and offered upstream. A debug log counter of closures run per frame shows the queue drains in a
    stream session (`nvapp::Application` needs a device, so this is not a gtest; the retained side is
    covered by the fake's frame clock).
  - `renderUI` gated in stream-host sessions, keeping `m_cameraManip->updateAnim()` (and the toasts);
    the frame-top `applyPending*` calls already run before the gate (pipeline-roadmap §8,
    improvements.md "Headless builds the whole ImGui UI every frame"). Fix the wrong "a headless
    stream has no UI pass" comment in `selectSceneNodeFromScript`.
  - **D1, a move-only commit:** every `GltfRenderer` member FV calls, or that
    `applyClickPickResult` reaches, moves from frozen `ui_renderer.cpp` into
    `src/renderer_selection.cpp` (Own): `pickAt`, `applyClickPickResult`, `updateSelectionFromPick`,
    `hasValidScene`, `isInteractivityPlaying`, `selectedNodeIndex`, `setGizmoHooks`,
    `visibleSceneBounds`, `getRenderNodeBbox`, `fitCamera`, `gizmoInput`, `setPickObserver`,
    `setShowGizmo`, `setHelperLines`, `setDepthOfField`, `setVisualization`, `setWireframe`,
    `setShowGrid`, `setShowAxis`, and the `NodeSelected` → `selectedRenderNodes` fill as a shared
    helper. Then, as the only behaviour change: the `SceneSelection` event callback is installed once
    in `onAttach`, not per frame inside `renderUI`, and the Scene Browser's `focusOnSelection` sits
    behind a hook only windowed sessions set.
  - B9: `scenefile`/`savefile` through `params.set`, and `vk_gltf_add_scene`, refused while `FvHost`
    is attached, through a pure `parameterFilter` header that `exposedParameters` uses.
  - fork-boundary.md (D1): classify the unlisted files the rewrite touches; add the scene-upload
    shaders and the new file names to the "Scene and upload" Own row (see "Ownership and threading");
    resolve `gltf_scene_external_assets.cpp` to Freeze and allow `sky_sun.cpp`'s scene lookup to
    change despite "port closely"; record `mcp_timing`'s tool names (`vk_gltf_list_timers`,
    `vk_gltf_measure`) as a harness contract.
- **Tests:** the filtered parameter list; the selection-fill helper (an `onAttach`-installed
  callback fills `selectedRenderNodes` on `NodeSelected` with `renderUI` never called).
- **Measure** (numbers, no need to ask): scene memory from the `Scene: … GPU memory` line over ten
  wears, before and after the drain; the `renderUI` gate's CPU per stream frame, against P0a.
- **By eye (user):** a stream session behaves as before: selection outline, gizmo, picks, Fit;
  mesh-pick mode in the Materials panel still outlines the picked surface; a double-click, and a
  click on empty space.
- **Exit:** suites green; deferred frees run in stream sessions; the FV runtime path no longer
  depends on `renderUI`.

#### P0c: fixes and the TLAS policy (M *est.*)

- **Entry:** P0a (P0b first is fine either way); D8 signed off.
- **Work:**
  - **TLAS always BUILD** (see "TLAS"), with `tlasPolicy` (see "New settings").
    `anyActiveStateChanged` stays and guards the `update` fallback.
  - **Fixes** (register rows marked P0c): B1–B5, B7, B8, B10, B11, B15, B16, B38–B42, B44, B48, B49,
    B55, B57.
  - **Pure extractions, one per test**, so the tests stay GPU-free (renderer.cpp, fv_host*.cpp,
    gltf_scene_vk.cpp and gltf_scene_rtx.cpp are not in `TEST_SOURCES`): the export-model preparation
    behind `GltfRenderer::exportSceneCopy` (B1); a `PrefetchPool` class for `SceneVk`'s
    `m_prefetched` (B8); a chunk planner over `CmdUploaderInterface` (B49); the instance-flag
    computation of `SceneRtx::updateInstanceFlagsCache` (B4); `GltfRenderer::uploadRuns` in a pure
    header; `FvView::describeFigure` / `describeModel` and the model-export factor copy in pure files,
    so the host mapping is covered before it is retargeted.
- **Deleted:** `SceneRtx::create`, `SceneRtx::updateBottomLevelAS(cmd, const Scene&)`,
  `Scene::collectRenderNodeIndices`, `Scene::updateRenderNodeDirtyFromNodes`, the second
  `clearSelection` in `loadModel`. Fix or delete `BM_SceneLoad_Simple` (always `SkipWithError`,
  `cube.gltf` missing).
- **Tests:** export leaves the live model byte-identical and the sun at its index; a 0-count index
  accessor gives no render primitive; the instance-flag function; prefetch claim and expiry; the
  chunk planner (fake uploader); the lowering helper; removed-node scans; `uploadRuns`;
  `describeFigure` with removed nodes; model labels from source indices;
  `updateAttributeBuffer`'s size check.
- **Measure** (timing, no need to ask): `TLAS build`, `GPU transform + TLAS update` and `AS update`
  on a dial, a bone and a prop drag, before and after the policy change; each fix's own number
  against P0a where it has one (B8 on a wear's `textures:` line).
- **By eye (user):** export the scene GLB twice, then move the sun and check it still moves and
  camera props didn't jump; take off a geograft so a whole material group hides, and the renderer
  survives; dial a figure while a GLB clip plays; drag a prop across the room in RTX; bake a texture
  onto a dialled box figure.
- **Exit:** suites green; TLAS build cost known; each fix's effect recorded.

### P1: seams on today's code (L *est.*)

- **Entry:** P0; D21 signed off.
- **Work:**
  - `SceneGpuView` over the legacy objects; `PathTracer`, `Rasterizer`, silhouette, pickers,
    `fillShadowAndGround`, DLSS snapshots and the `hasPlayableAnimation` callers read through it.
    Draw records carry buffer offsets (all 0 on legacy). The gates that ask `getScene()` today move
    to `hasContent()`, `bounds()`, `renderNodeCapacity()` and `memoryStats()`: `onRender`'s
    empty-scene return, `silhouette`, `updateGizmoAttachment`, `fillShadowAndGround`,
    `aerialPerspectiveEyeAltitudeKm`, `sceneBounds`, the path tracer's bounds, the rasterizer's
    `getScene() == nullptr` checks, the memory log line, `benchmarkMemorySamples`, and the moved
    `pickAt` / `hasValidScene`.
    *Done 2026-10-27 (renderer c0b9ebd, f050347): src/scene_gpu_view.hpp, `LegacySceneGpuView`,
    `Resources::gpuView()`. Kept legacy-only, as the inventory says: the scene-load memory log line
    (it is `createVulkanScene`'s) and `onRender`'s dirty-flag and deform checks for DLSS motion
    (the frame's sync result, P3a1's `SyncResult`).*
  - **The legacy-scene inventory.** Every `getScene()`, `getModel()`, `editScene()`,
    `hasValidScene()`, `sceneVk` and `sceneRtx` use outside `src/ui_*`, each with a disposition:
    through `SceneGpuView`, legacy-only, or unreachable in stream sessions. It goes into
    developer.md. A debug check on `Resources::getScene()` / `getModel()` logs, once per caller, when
    `sceneBackend=retained` and the caller is not on an allow-list; from P3a1 every by-eye session
    runs with it on.
    *Inventory done 2026-10-27 (renderer f050347, developer.md "The legacy scene and
    `SceneGpuView`"). The debug check moves to P3a1, with the `sceneBackend` setting it is keyed on.*
  - The `GpuBackend` interface (Vulkan-free header, handles as opaque `uint64_t`) and
    `FakeGpuBackend` (tests/common) with self-tests, including the frame clock that runs retire
    closures a frame cycle later. `ResidencyOracle` comes in P3a1, with the logic it observes.
    *Done 2026-10-27 (renderer 63edc06): src/scene_gpu_backend.hpp, tests/common/fake_gpu_backend.*,
    `test_fake_gpu_backend` (13 tests). Misuse the fake can see itself (dead handles, ranges, an
    invalid refit or TLAS update) goes to `errors()`; the invariants that need the scene are the
    oracle's.*
  - `fv_scene_map` extracted from `Impl::compose`'s attach and `FvView::setProps` into the test
    build, with the legacy addressing oracle (oracle 8 below).
    *Done 2026-10-27 (renderer 24276db): `fv::mapFigure` (the figure's rebased maps and each mesh's
    vertex-set owners, replacing `GltfRenderer::vertexSetOwnersOfMesh`) and `fv::SceneMap` (glTF
    node or picked render node to prop, topic node and surface; `FvView::PropNodes` is an
    `fv::PropAddress`); `test_fv_scene_map`.*
  - The `{scene:true}` export built fresh from host state through the composer, replacing P0c's
    copy (see "Export", D21): figures through `buildGltf` with the live `BuildOptions` and
    FvMaterials' resolved textures, on the app thread; models from `prop->model` plus the live
    materials (a new `FvMaterials::currentModelMaterials()`); cameras and lights from the props.
    Fixes B12–B14 and B58.
    *Done 2026-10-27 (renderer 48f3cab): `FvHost::Impl::exportScene`, sharing `buildOptionsOf` and
    `partOf` with compose; `fv::composer::stripForFile`. Removed items were never in a fresh build
    (`drawing` skips them); an item hidden with `wardrobe.visible` stays, marked hidden, as a hidden
    light does. No `currentModelMaterials()` was needed: `editedModel` lays the edits over the file's
    materials as the single-model export does. Not done: the JSON diff against today's export and the
    `morph.set` test, which need the host in the test build (the export runs on the app thread, so a
    morph can't land part way). A scene without a camera prop now exports no camera (the old export
    wrote the free view into one).*
  - An inventory comment in `scene_gpu_view.hpp` of every per-slot side table (the "side-table
    registry"), so a new slot-indexed buffer can't be forgotten. *Done 2026-10-27 (renderer c0b9ebd).*
- **Tests:** `test_fv_scene_map`, fake-backend self-tests, export contents (no sun, current lens,
  real light intensities, no taken-off items, sheen, pointer and interactivity content stripped), the
  export JSON diff against today's on an unedited scene, a `morph.set` during an export leaves its
  bytes unchanged.
- **Measure:** the export's duration (short).
- **By eye:** raster and RTX on a dressed scene: select, pick a surface, gizmo-drag a prop, pose a
  bone, Fit; nothing changes. Open an exported GLB in Blender.
- **Exit:** no visible change; both paths draw through the view; the inventory checked in.

### P2: `RetainedScene`, importer, feed, exporter, test-only (XL *est.*)

- **Entry:** P1; D2, D9, D12, D14 and D23 signed off.
- **Work:** the target architecture's CPU half in Vulkan-free sources added to `TEST_SOURCES` and
  to the benchmark list (both hand-kept). The test target compiling is the check that no Vulkan
  header leaked in. Includes the importer (`src/scene_import_gltf.*`, with its document-order mode
  and D23's extension handling), the feed (`figure/feed/` + `src/fv_figure_feed`), the lowering
  helper's use by the feed, `ClipPlayer`, feature refcounts, bounds, the exporter's retained input.
  `scene_feature_detection.cpp` joins `TEST_SOURCES` for oracle 5.
- **Tests:** oracles 2a, 3–7 and 9 below; `fv_parity` gains a `{"feed": n}` step timed like
  `{"build": n}`, over `figure/feed/`.
- **Measure:** `fv_parity` feed vs build on native_test (GPU-free, cheap).
- **By eye:** none; nothing is wired.
- **Exit:** every parity oracle passes on every fixture; the store-level fuzz (2a) runs 10⁴ random
  ops *(est.)* clean.
- **Status 2026-10-27: done.** In the renderer's `fv-native`, which the app pins:
  - e4ca3ae: tangents over plain arrays; `primitiveGeometryError` shared.
  - ed03d2a: the handles and the entity store.
  - 344c488: the importer. Parity with `Scene::takeModel` on a fixture and 108 sample files
    (oracle 3).
  - 3265a0f: the exporter. GLB round trip over 124 files (oracle 9, first half).
  - a7b6d2f: the feed. Oracle 4 on the Box Figure, plain and PBRSkin, after each of: a load, a dial
    with a pose and a rebind, hidden polygons (a whole group), a hidden node, a taken-off node, a
    material edit and a late texture. DAZ instances with a normal map are covered too.
  - 6e3d7e5: feature refcounts (oracle 5). `RetainedScene::features()` counts the materials drawn
    submeshes use, kept up by every material and instance edit; `detectMaterialFeatures` is the
    per-material half of `detectSceneFeatures`, which now unions it (same result). Held to
    `detectSceneFeatures(exportGltf(scene))` after seeded random edits on the 2.1 fixtures, the
    samples and synthetic materials. `SceneChanges::features` says when the set moved; nothing reads
    it until P3 rebuilds variants from it.
  - 7d842c8: the tangent one-ring (oracle 7). `tangentAdjacency` and `updateTangents` beside
    `computeTangents`, whose arithmetic is now three shared helpers, so the one-ring is a full
    recompute bit for bit (memcmp) on seeded meshes with seams, degenerate faces and NaNs, at both
    sides of the side-by-side threshold, and on the Box Figure body under a dial. The feed's moved
    path uses it.
  - 450479d: clips (oracle 6). `ClipRecord` under a `ClipId`; the importer hands each clip's
    reference to its caller (`ImportResult::clips`), the exporter writes them back (oracle 9 compares
    them). `rs::ClipPlayer` ports `AnimationSystem`'s evaluation; `RetainedScene::jointMatrices`
    gives `inverse(world[mesh]) · world[joint] · IBM`. Held to `updateAnimation` and
    `computeSkinning` bit for bit at keys, between them, outside them and looped, on a fixture and
    13 samples. Morph weights are reported per entity (`SceneChanges::morphWeights`), no longer as a
    vertex edit of every part mesh.
  - 038c532: `checkFeed` (src/fv_figure_feed_check.hpp), every `checkBuild` check with a store
    counterpart. Clean after every feed test step; eleven corruptions of a fed record each give
    their problem.
  - 1d7d23b: `fv_parity`'s `{"feed": n}` step, timed beside the build, with `checkFeed`. On
    native_test: the plain figure's first build 1.3 ms against a feed of 0.9 ms; with the outfit and
    hair 18.5 ms against 20–21 ms, and 10.4 ms for a sync with nothing changed, 8.6 ms of it the
    lowering's emitters and strand votes.
  - 0525cca: the store fuzz (oracle 2a). 20 seeded sequences of 500 ops over the store and the
    figure feed (24 op kinds), invariants after every op (refcounts counted from scratch, the tree,
    world and shown, features, `checkFeed`, handles kept, `takeChanges` against what the op must
    report) and a fresh store replayed from the fuzz's own account every 20 ops, compared as
    multisets keyed by owner tag. 10⁴ ops in about 7 s, clean; a 3×10⁵-op soak was clean too. Six
    store bugs planted by hand were each caught.
  - 298a03b: legacy `AnimationSystem` fixes the oracle found. A STEP rotation key was read through
    `glm::quat(vec4)`, as Euler angles; exactly on a STEP channel's last key the next-to-last key's
    value was held. Both now as glTF says, in the player too; oracle 6 has no allowance left.
  - 9e01ea6: the benchmark list gains the retained sources, and five benchmarks on the Box Figure:
    `BM_BuildGltf` 73 µs, `BM_FeedFigure` 43 µs, `BM_FeedFigureAgain` (a sync with nothing changed)
    38 µs, `BM_RetainedImport` 15 µs and `BM_SceneTakeModel` 28 µs. The second sync costing nearly
    a first feed is the per-sync lowering below.

  Deviation: there is no `figure/feed/` directory. The feed's figure half is
  `build::drawing`, `build::lowering` and `build::figureMaterial` in gltf_build, shared with the
  build. The rest is `src/fv_figure_feed`, so `fv_parity` links the store's Vulkan-free sources.

  Known simplifications:
  - The feed keeps one texture list per figure that only grows. A texture no material uses any
    more stays until the feed goes.
  - Every sync lowers every material again; there is no per-revision cache yet. It is 10.4 ms per
    sync on a dressed figure, so the cache is needed before the feed runs per frame (P4).

  Open, for the phases that wire it:
  - Can a prop hang from a figure bone (a hat under the head)? **Yes, since 2026-10-28** (renderer
    protocol 14, `prop.set`'s `bone`): `PropSpec::parentNode` puts the prop root under the bone's
    entity once the figure is fed, `checkFeed` skips another prop's subtree (by `owner.prop`), and
    only the figure's posable bones are offered, which no take-off removes. A new node placed among
    fed siblings only puts it before or after a rider, which orders nothing that matters. Found
    with it: a prop that went destroyed what rode on it (its root was under the removed one), and
    the rider came back empty; `PropFeed::sync` now lifts riders out first
    (`FvPropFeed.WhatRodeOnAPropThatWentStays`).
  - Where clip references live once wired (P4): `AnimationControl` keeps a `ClipId`; today the
    importer's caller holds the reference.
  - A channel writes nothing before its first key or after its last (legacy's behaviour, kept);
    glTF clamps to the first or last key. Changing it is a look change for clips whose channels
    have different key ranges.
  - A reorder (`setParent` to the same parent) reports transforms and visibility for the subtree
    although nothing moved; structure alone would do.
  - A mesh released once too often while an instance draws it leaves that instance's feature
    counts behind (caller misuse; unguarded).

### P3a: retained residency for static content (XL *est.*, two parts)

- **Entry:** P2; D10, D15 and D17 signed off, and D13 if wanted. D10 comes first because P3a1 is the
  first commit where retained code is reachable, which changes the renderer CLAUDE.md invariants
  (breaking one is "Ask first").

#### P3a1: geometry, slots, acceleration structures, materials, lights (L *est.*)

- **Work:**
  - The planning logic in `src/scene_residency.cpp` (Vulkan-free, in `TEST_SOURCES`), observed by
    `ResidencyOracle`; `RetainedSceneVk` (`src/scene_residency_vk.*`) only binds it to
    `VulkanGpuBackend` and implements `SceneGpuView`. Per-stream buffers, capacity-sized slot
    buffers with holes, the shader's hole skip (`kInvalidRenderNodeMapping`), pending instances,
    materials and their textures created at scene replace, lights, IES, the emissive table,
    `GltfScene`, BLAS per prim in the frame command buffer over the bounded scratch
    (`blasScratchBudgetMB`), capacity TLAS, residency groups, `GPU BLAS build` / `GPU TLAS build` for
    retained.
    *In progress 2026-10-27. Done (renderer 5dad1ef): `rs::Residency` for geometry and instances
    (stream buffers per mesh, a prim per drawn submesh with its index buffer and BLAS, slots with
    holes, capacity tables, the capacity TLAS, `GltfScene`), `ResidencyOracle` (I1, I2, I3, I13,
    I17, the leak half of I5) and oracle 2b over store edits. Then (renderer 83c928b, 6f5c9bd,
    dfcdb2a): `scene_material_bits.hpp` and `scene_gpu_tables` shared with legacy; texture slots per
    (texture, sampler) over one image per texture, sampler slots, the material and texture-info
    tables converted whole through `MaterialCache::append`, TLAS flags and masks, the raster lists,
    lights in document order and the emissive table, with I4, I6 and the lists in the oracle. The
    emissive rebuild is not debounced yet; IES on retained is not done (the store carries no
    `EXT_lights_ies`). Then (renderer 4518ee8): `VulkanGpuBackend` (BLAS builds queued into scratch
    batches under `blasScratchBudgetMB`, I8, planned in `scene_residency_vk_util` and unit-tested)
    and `RetainedSceneVk`, one class for the raster and RTX halves since the view needs both;
    neither is reachable yet. The fake now flags a build over unfenced uploads, a TLAS build over
    unfenced BLAS work, and uploads or builds left unfenced for the frame; that found the residency's
    refits running with no barriers, now fixed. The importer resolves image URIs
    (`ImportOptions::imageSearchPaths`). Compaction and the deform passes stay unimplemented on the
    backend (P7, P3b). Then (renderer 8c42bd6, 0a4c94b): `chooseSceneBackend` /
    `retainedCannotTake` and `LegacyDirtyBridge` (`scene_coexistence`, with the bridge oracle), and
    the wiring: `sceneBackend` and `blasScratchBudgetMB`, `createRetainedScene` in place of
    `createVulkanScene` at `loadModel`, `syncRetainedScene` in place of the legacy per-frame paths,
    `gpuView()` over the retained scene, the mcp_scene edit refusal, the bitmask's idle wait gone,
    FvHost's recompose on a switch, and the D10 docs. Each retained `loadModel` makes a new
    backend (so no texture reuse across composes yet). Then (renderer 9f6ec61, f82c532, 79d011c,
    fc7cba5): `GPU BLAS build` / `GPU TLAS build` at a retained scene replace (timestamps around
    the backend's BLAS flushes and TLAS builds; a frame's re-import is not timed); the
    legacy-accessor debug check (`Resources::getScene()` with a `std::source_location`, the
    allow-list in `rs::legacySceneUseAllowed`, logged once per call site; the two
    `KHR_interactivity` steps are skipped in a retained session); the emissive debounce (an
    emitter's vertex writes mark the table stale, one rebuild `emissiveSettleFrames` = 8 frames
    after they stop, under the `emissive rebuild` summary line; I6 skips while it settles);
    `residencyMinInstances`, filtered. Then (renderer 08eaac8): IES, the store holding the profiles
    (file and samples, append-only) and an IES node's light as a `LightRecord` with `ies`, standing
    alone as legacy draws it; profile loading (`nvvkgltf::loadIesProfiles`) and the light row
    (`packIesLight`) shared with legacy, the bridge carrying the node's multiplier and colour, the
    export writing `EXT_lights_ies` back. Still open in P3a1: the measurements below. The hole skip
    in `update_render_instances` is not needed while retained runs no GPU transform pass.*
  - `finalizeSceneSetup` split into "scene replaced" and "content changed" hooks. In a retained
    session `loadModel` builds only the CPU `nvvkgltf::Scene`; no legacy GPU object is created, and
    the legacy per-frame GPU paths are bypassed (see "Coexistence").
  - `sceneBackend=auto` in stream-host sessions: decided per scene replace, logged with the prop that
    forced legacy; the composed model is **document-order imported** after `takeModel`. A switch is a
    scene replace through the retire queue. Content `auto` can't take falls back.
  - A v1 host-API translation keeps `setNodeTransforms(gltf node)`, `vertexSetOwnersOfMesh` and
    `setInverseBindMatrices(skin)` working through the import map, and the `LegacyDirtyBridge` carries
    the host's `editScene()` light, material, visibility and texture edits; near identity because of
    document order. The host is unchanged. Until P3a2, a texture the bridge sees added (a bake)
    re-imports the scene, as legacy's `rebuildVulkanSceneFull` does today.
  - mcp_scene's edit tools refused while the backend is retained.
  - The bitmask's idle wait goes (capacity-sized, grown with a deferred free).
  - Docs (D10): the renderer CLAUDE.md invariants "RenderNode / RenderPrimitive arrays are derived"
    (retained: instances derived from entities, incrementally) and "The two render paths share
    resources" (one backend per session behind `SceneGpuView`), RENDERING_ARCHITECTURE.md, and the
    new settings in developer.md.
- **Tests:** oracle 1 and oracle 2b on the fake through `scene_residency.cpp`; the bridge oracle;
  after a backend switch only one backend owns GPU resources; a hole's mapping row equals
  `kInvalidRenderNodeMapping`; I8's scratch bound on a scene larger than the budget; a scene replace
  leaves no pending group when `loadModel` returns; the filtered settings list.
- **Measure:** `loadModel` legacy vs retained on a models-only scene; peak scene memory on the
  `Scene: … GPU memory` line (retained must not hold both backends' buffers); `GPU BLAS build` and
  `GPU TLAS build` for both; `emissive rebuild` on an emissive prop.
- **By eye:** a models-only scene (several GLBs, lights, a camera) on both backends, switched with
  `sceneBackend` (a scene replace): materials, transmission, emissive light, hide and show, material
  edits, the walk-through mask; with document order the images should match pixel for pixel. The
  legacy-accessor debug check logs nothing unlisted.
- **Exit:** models-only scenes identical in both backends; the oracle clean; no unlisted legacy
  accessor logged.

#### P3a2: textures, spans, OMM, variants (L *est.*)

- **Work:**
  - `TextureStore` with incremental descriptor slots (add and free), the grace list, the prefetch
    claim and worker decode, used for incremental adds; a scene replace stays synchronous through P4.
    A bake into an untextured model adds a texture instead of `rebuildVulkanSceneFull`.
  - Texture-info spans with the per-material allocator, the repack and the uint16 hard error.
  - OMM on retained (per-slot storage, presence refcount); `auto` stops falling back for it.
  - Feature refcounts and the `VariantCompileJob` activation mechanism (D15) for incremental edits.
  *In progress 2026-10-27. Done (renderer 9ed6618): a residency replace no longer hands out texture
  and sampler slots still in flight (`clear()` made fresh pools, so a re-import's textures were
  overwritten by the old slots' default-image writes a frame cycle later). Then (renderer 3f1214f):
  one decode per image key (`rs::textureKeyOf`: file path, size and write time, or a hash of held
  bytes or pixels, and the colour space), shared across textures; the grace list under
  `textureGraceMB`, trimmed after each sync; the `RetainedSceneVk` kept across a cleanup that keeps
  images (`Resources::retainedSpare`), so a recompose decodes only what is new. Then (renderer
  3d580b7): a sync's images decoded in one `GpuBackend::createImages` batch, side by side on the
  worker pool, the host's prefetches claimed (`SceneVk::takePrefetchedFile`). Then (renderer
  84f8deb): texture-info spans per material slot (`MaterialCache::convertOne`), an edit uploading
  its row and span only, the repack and the refusal with notices, I18 in the oracle. Then
  (renderer 3a094a5): the bridge carries textures appended to the legacy model (a bake, including
  the first onto an untextured model), extending the import's texture table; an image replaced, a
  texture removed or a sampler edit still re-imports. Every FV texture add is a bake, and the bake
  worker now prefetches its file, so the decode happens off the app thread and the sync claims it;
  a renderer-owned decode worker for other incremental adds waits for P5's groups. Then (renderer
  9b1f85e): `EXT_mesh_opacity_micromap` on retained. The importer reads a micromap into one
  shared record (`rs::OpacityMicromap`) and each primitive's link into its submesh
  (`rs::MicromapUse`), checked as `SceneOmm::create` checks them and also for links that would read
  past the micromap; the exporter writes them back. The residency builds a micromap once for the
  prims that link it (`GpuBackend::buildMicromap`, recorded ahead of the BLAS builds, its inputs
  freed after the build), gives each prim its micromap index buffer, and retires the micromap
  after the last BLAS that links it. Each `VulkanGpuBackend` BLAS keeps its link at a stable
  address. `hasOpacityMicromaps()` counts the prims that link one, and I21 is in the oracle. `auto`
  no longer falls back for OMM. A first micromap still compiles its variant on the render thread,
  as legacy does. Then (renderer a886a41): on retained, the optimal build's feature set comes
  from the store's refcounted features (materials bound to live instances), grown only until the
  next scene replace. The residency takes the live variant's features
  (`Residency::setShaderFeatures`): a material edit needing a feature the variant lacks is held,
  its slot keeping its row (through a repack too), until a sync whose variant has the feature.
  Then (renderer 805af88): the `VariantCompileJob`. When the wanted variant only adds scene
  features and nothing drawn needs them (`SceneGpuView::variantMayBuildOffFrame`), the live variant
  or a cached one standing in keeps drawing while a worker builds the wanted one. The job is an
  immutable snapshot built on a Slang compiler of its own (`VariantJobs`, tested with a fake
  compiler). At frame top the result enters the variant cache with its SBT and the cached swap
  takes it, with no queue wait; with DLSS on, the other DLSS state's variant builds next. A failed
  job, a setting change and a scene replace's variant still compile before the frame. Every
  composition is a scene replace until P5, so in P3a2 only a carried material edit (a Material
  panel change that adds transmission or volume, say) with the optimal shader on takes this path.
  The P3a2 work is done; the measure and the by-eye checks remain.*
- **Tests:** `test_retained_textures`, `test_retained_materials` (spans, repack, the uint16 error),
  I18, a fake compiler showing a `VariantCompileJob` holds no reference to `Resources`.
- **Measure** (asked for in one line, about 5 min *est.*): the variant hitch with `optimalShader` on
  and a model that adds a feature bit (transmission or volume), and on adding an OMM model.
- **By eye:** a texture swap; a bake onto an untextured model; an OMM GLB prop (hair cards or
  foliage) in RTX; a transmission prop added with the optimal shader on (the stream keeps running).
- **Exit:** `auto` falls back only for interactivity, animation pointer, non-default variants and
  external assets; the oracle clean.

### P3b: deformation on retained (L *est.*)

- **Status 2026-10-28: code done, on `fv-native`.** Built on the renderer's `ccr-15dbccca-hgsc1p`
  over 805af88 and fast-forwarded into `fv-native` at e0ca635. D11 signed off 2026-10-28 (not carried).
  - 391ea53: the frame-to-write barrier (B62); `DeformDispatch` as the shaders take it; the fake
    runs deform passes and checks their fences.
  - 06982d2: drawers, the morph-then-skin passes with their skip cache, the packs, the DLSS
    motion tables; oracle I10, I12, I14 and I22; `test_retained_deform`; the residency fuzz skins
    and morphs.
  - 9b8cfd5: legacy's morphed skin skinned twice on a pose (B63).
  - 5cb8a62: the passes on Vulkan (`DeformPipelines`, shared with `AnimationVk`); dials, rebinds
    and morph weights through the bridge, tangents remade over the moved vertices' one-ring; the
    path tracer binds the retained motion tables.
  - 6c1e58f: clips play in a retained session (`evaluateClip` on the CPU scene, carried by the
    bridge).

  - 664b572 (2026-10-28): `auto` takes figures. `retainedCannotTake` lists only
    `KHR_animation_pointer` channels (the bridge carries a clip's node channels, not what a pointer
    writes), `KHR_interactivity` and external assets. FV runs retained by default;
    `sceneBackend=legacy` is the way back.
  - `residencyRetireOnReplace` moves to the end of P4. Through P3b instance slot *i* is render node
    *i*, which the pickers, the selection outline and `drawRecord(renderNode)` rely on; a replace
    that retires and reallocates gives the new scene other slots, so a session with it on would
    pick wrongly. Once P4 puts the host and the pickers on handles it is the stress run before P5's
    real holes.

  Open:
  - Tangents on the morph-flush pool: **closed 2026-10-28.** On the app thread they halved the
    raster dial drag, so they wait for the mesh to be still for 100 ms instead (B73; renderer
    74f8bd0). No pool.
  - The readback of the packed normal matrices: closed 2026-10-28 on the fake, which reads them at
    their stride as the shader does (`RetainedDeform.ASkinTurnsTheNormalsByItsBones`, renderer d6e813c); the stride
    is a `static_assert`.
  - The measurements: **taken 2026-10-28** (harness `--drags`, 4K, HEAD against legacy at
    664b572, after B71–B73). Raster dial drag 41.3 fps (legacy 40.2), `applyMesh` 3–6 ms a
    frame (legacy 6.0), GPU 13.2 ms (11.5); RTX dial drag 16.3 fps (14.7). Bone drag raster 57.2
    fps (57.2), RTX 18.0 (16.3); prop drag raster 57.3, RTX 18.1. Validation layers (with
    synchronization) clean over a full drags run, prop add and remove included.
  - The by-eye checks.
- **Entry:** P3a; D11 signed off.
- **Work:** slot-keyed deform tasks, clips, `VertexUpload` by `MeshId` behind the v1 translation and
  the bridge, previous positions per prim slot, capacity-sized DLSS instance motion, batched refits,
  tangents that follow dials (on the morph-flush pool), the packed normal-matrix stride check.
  `auto` now takes figures: FV runs retained by default, still rebuilding per composition.
- **Retire stress setting.** Every composition is a scene replace with an idle wait, so slots come
  back dense and real GPU traffic never sees a hole or a reused slot until P5. The debug setting
  `residencyRetireOnReplace` replaces the replace's idle wait with retire-and-reallocate: every
  composition then exercises retirement, capacity growth, high-water marks, generation guards and
  deferred frees on the GPU. It is safe only because no legacy GPU objects exist in a retained
  session. The user runs one ordinary session with it on, under the validation layer in a debug
  build.
- **Tests:** animation parity, tangent parity, fake-backend tests for skin outputs, refit lists and
  previous-position initialisation; the lavapipe skinning dispatch if D13 is taken.
- **Measure:** the `dial:` line (`DialTiming`), `Live edit reconcile`, `AS update` and the pose-drag
  GPU timers stay flat against P0a (short, by request); tangent time per dial step on the body, on
  the pool.
- **By eye:** dials, pose, dForce drape and collision; DLSS on while orbiting a posed figure; hair
  anisotropy and normal-mapped skin after a strong body dial (tangents now follow); a GLB clip
  playing; raster against RTX; one session with the retire stress setting on.
- **Exit:** FV default retained; legacy one setting away; tangents current within est. 2 frames of a
  dial's settle.

### P4: the host on handles (L *est.*)

- **Entry:** P3b default; tangents current within est. 2 frames of a dial's settle (without them,
  removing compositions would stop the accidental tangent refresh); the legacy-accessor allow-list,
  over a P3b session, holds only the v1 translation and the bridge; D4, D19, D21 and D23 signed off.
  `fv_host.cpp` is split move-only along its seams (one file per area, `fv_host_impl.hpp`), so new
  code lands in the file of its area.
- **Status 2026-10-28: done in code; the by-eye checks are open.** The compose-children
  measurement is P5's now (compositions feed deltas; see there).
  - a86bb9f: a stream session takes the retained scene whatever it holds, leaving out what
    `retainedCannotTake` names (logged with its prop, D23). `sceneBackend` is start-up only and
    filtered; `--sceneBackend legacy` is a developer's way back until the host feeds the store, and
    the live switch (`setRecomposeRequest`) is gone.
  - 18a9ae6: the feed's narrow syncs (`syncTransforms`, `syncVertices`, `syncSkins`, `syncMaterials`),
    which leave the store as a sync would for that change alone, without lowering every material.
  - d9c5605: the flip. A composition clears what the host fed and feeds `GltfRenderer::hostScene`
    (a session-long store) from host state: prop roots, figures through their feeds, models through
    `importGltf` under their roots (D23 notices once per prop), cameras, lights and the sun as
    records; `replaceHostScene` makes it resident. FV sessions create no `nvvkgltf::Scene`. Live
    edits write the store (the feed's narrow syncs, entity and record edits); FvMaterials lowers a
    figure edit with its own options and the feed writes it. Selection, the gizmo, the pick
    observer, framing, the sky sun and clips are on handles (`selectEntity`, `GizmoHooks` and
    `InstancePick` on `EntityId`, `ClipPlayer` on the store); `fv::SceneMap` maps entities and
    materials to props. Clips keep their numbers while their prop is in the scene: protocol 9,
    with the app (`PROTOCOL`, `current: null`). P4 rebuilds every prop at each composition, so
    handles are new after one; P5 feeds deltas.
  - bacf1e5: the coexistence goes: `loadModel`, `createRetainedScene`, `LegacyDirtyBridge`,
    `sceneBackend` and the backend choice, `setNodeTransforms`, `setInverseBindMatrices`,
    `renderPrimitivesOfMesh`, `scene_coexistence` and the legacy-accessor check (a stream session
    has no legacy scene). The renderer CLAUDE.md, RENDERING_ARCHITECTURE.md and developer.md say
    so (D10's invariant text).
  - (app) D19: an image sequence's export refuses structural commands while it runs
    (`sequence.ts:structuralCommand`, the gate in `native.cmd`; `test/sequence.test.ts`).
  - 7c7b881: `residencyRetireOnReplace` (debug): the replace syncs the newly fed scene into the backend
    it has, so every composition retires the old slots and reallocates (the store is the session's,
    and a composition feeds under new handles). The by-eye run with it on is the user's.
  - Open: the measurements (the compose children, asked for) and the by-eye checks below. P4 rebuilds
    every prop at each composition (the feed and the import run again, every BLAS is built again);
    P5 feeds deltas. A model with IES profiles adds them to the session store again at each
    composition (the store's profiles are append-only): bounded by compositions, cleared by nothing
    yet. The opacity-micromap hardware warning createRetainedScene gave is not given by
    `replaceHostScene` yet. Both closed 2026-10-28 (renderer 8b08f7f): the store gives the index of
    the same profile already there, and the residency gives the micromap notice once.
- **Work:**
  - Host API v2: `FvHost`, `FvView`, `FvMaterials`, gizmo hooks, selection, the pick observer and
    the sky sun on handles (the consumer table).
  - `compose()` becomes "clear retained, feed every prop from host state": figures through the
    feed, models through `scene_import_gltf` of `prop->model` (packages shared by duplicates),
    cameras, lights and the sun as records. No `buildGltf`, `compose` or `parseScene` on the live
    path; FV sessions stop creating `nvvkgltf::Scene`, and content retained can't take is imported
    degraded with a notice (D23). `sceneBackend` is filtered out of `exposedParameters`.
  - The outer scope stays `compose <label>` with its `Wearing`/`Adding` labels; children `feed`,
    `upload`, `AS record`, `attach`.
  - Stable clip ids and protocol 9, landing with the app's changes 1 and 2; renderer and app ship
    together.
  - Docs: the renderer CLAUDE.md invariant "Scene editing is non-destructive and fully undoable"
    becomes: `SceneEditor` + `undo_redo` for the windowed editor, the app's undo for FV, and the
    retained mutation API as FV's single route (D10).
- **Deleted:** the v1 translation and the `LegacyDirtyBridge`; `Placement`,
  `PropNodes::gltfOf/materials`, the base offsets, `partOfNode`; `addSun` on the live path;
  `describeModel` over the composed model; `editScene()` and `getModel()` in `src/fv_*`.
- **Tests:** `test_fv_scene_map` on retained; vitest clip-id cases for `exportSequence` and
  `ExportDialog`; one importer test per degraded extension.
- **Measure:** the compose children: the first real saving (asked for: harness, about 15 min).
- **By eye:** a stream session with no legacy scene renders, picks, frames and drags; wear, take
  off, geograft, add and remove props, reparent, reorder, duplicate a model; pick surfaces in the
  Materials panel (correct `m:i`); export; an animated GLB keeps its clip across adding a lamp; an
  OMM GLB prop and a `KHR_interactivity` GLB load (the latter with its notice).
- **Exit:** no glTF index left in `src/fv_*` except import and export; a grep for `getScene()` in
  renderer*.cpp, sky_sun.cpp and renderer_selection.cpp finds only legacy-branch uses.

### P5: incremental structure (L *est.*)

- **Status 2026-10-28: code done; measurements and by-eye checks open.**
  - 3fe9e48: `fv::PropFeed` (Vulkan-free) feeds the props' changes in place: what came, what went
    (destroyed, its instances retiring at their frame), a figure whose wardrobe changed fed again
    keeping the handles of what it still has, the rest set in place. Only the first composition is a
    scene replace; after it each frame's sync takes the changes, with no device wait. The
    selection, the clip and the camera stay (D5); the first geometry is framed once. A worn
    figure's materials are extended (`FvMaterials::extend`), keeping edits, bakes in flight and
    failures; topics go again only for the props that changed. "Auto" ground is the store's lowest
    drawn point after each composition (D6). Tests: `test_fv_prop_feed` (handles kept, a cycle
    refused, every delta synced into a residency clean by the oracle with no device wait).
  - Deviations: a duplicated model imported its file again (no shared meshes or BLASes); since
    2026-10-28 (renderer 359378b) it takes its source's mesh records, so they share streams, prims
    and BLASes. A
    structural add whose material needs a feature the variant lacks compiles it before the frame,
    as a replace did, and a sync decodes the images it needs in the frame (the load and wear workers
    prefetch them): no group is held pending, so the job ends when the composition returns, as
    through P4. Bakes carry the attach generation, not one per material. `drain()` after a figure is
    fed again stays, as a saving: what it drops the feed has already taken.
  - Measured 2026-10-28 (harness, 4K): the hair wear's render thread is wearBase 23 + commit 25 +
    compose 29 ms, about 77 ms against P0a's 310; the SITB outfit's four items compose in 14 ms,
    the G9 add-ons in 14; five Khronos props in 6–9 ms per composition. Load: the figure 0.80 s,
    with its add-ons 1.72 s (legacy 0.67 / 1.79). The emissive rebuild, with DamagedHelmet (an
    emissive map) added to the harness scene and dragged 30 steps (each moves an emitter): 31
    rebuilds, 0.52 ms mean, 0.84 max. Open: the by-eye checks below.
- **Entry:** P4; D5, D6 and D7 signed off.
- **Work:**
  - Per-prop deltas: add; remove (hidden at once, freed at retire); reparent (`setParent`, keeping
    the world transform); reorder (host order only, no GPU state); duplicate a model (shared meshes,
    own materials).
  - Wear: the feed's diff appends the new nodes, meshes and materials, uploads and builds only those.
    A geograft is an index update plus a rebuild of the body's affected BLASes; take-off removes the
    item's instances, and its meshes and materials go at retire.
  - **The host maps grow without an attach.** `FvMaterials::extend(newMaterialIds)` lowers,
    publishes and registers the appended materials (today a wear re-runs `FvMaterials::attach`,
    which resizes `m_count`, `m_options`, `m_meshesOf`, `m_forceDouble`, `m_applied` and
    `m_originals`; without it, the `m_count` bounds checks drop edits and bakes on the new item's
    surfaces and its `materials/` snapshot is incomplete). `FvView`'s node and topic maps extend the
    same way. `m_generation`, today attach-scoped, becomes per material: a take-off or prop removal
    drops that material's in-flight bakes, and a wear drops none.
  - Job end on the group's resident event, after any pending morph flush and add-on work (see
    "Job-end semantics"); async texture decode and the D15 compile job for structural adds.
  - Auto ground and the firefly clamp: retained reports `autoGroundHeight()` and the clamp
    recalibration on a bounds or emitter revision, and the host re-sends just those two keys (D6),
    staying their only writer. No camera reset or `frameIn` dance except first-geometry framing;
    selection kept (D5); no clip reset. `ComposeRequest` batching, `after`/`settle` and the `Unwind`
    guarantee kept.
  - `loadModel`'s idle wait leaves the structural path; it stays only for `scene.clear` and scene
    open.
- **First real holes.** This is the phase where holes and slot reuse first run with real GPU
  traffic in normal use (P3b's stress setting excepted). The by-eye list below is aimed at it.
- **Deleted:** `compose()` on the live path, `Loaded::prebuilt`, `drain()` after apply,
  `cameraRestore`/`frameIn` except first framing, the clip restore by (prop, name), `applyLighting`'s
  per-load re-send.
- **Tests:** the fuzz through the host map (oracle 2c); a wear emits ops only for new meshes
  (capture sink: no BLAS op for existing slots); geograft index replacement; job-end ordering
  (vitest with a mocked renderer, and a mocked slow morph flush); zero `waitIdle` on every structural
  op; after a no-compose wear, an edit to a surface of the new item is applied and published; a bake
  that completes after take-off is dropped; a bake for a surviving material that completes during a
  wear is applied.
- **Measure:** wear render thread and the wear frame's GPU time against P0a (harness, asked for);
  `emissive rebuild` during a structural edit.
- **By eye:** wear and take off repeatedly on a dressed figure, then undo a take-off (a re-wear, as
  today); remove a figure and undo (a reload, as today); edit and bake a surface of a just-worn item;
  add and remove lamps while a clip plays and while the camera orbits under DLSS (no smear on slots
  that were reused); pick surfaces after several removals (picks name the right surface); open a
  saved scene (no re-composition flicker); auto ground after adding a lower prop, and a manual ground
  height that survives a wear; RTX accumulation not restarted by an unrelated edit.
- **Exit:** no full GPU rebuild on any FV edit; the numbers recorded.

### P6: delete and document (M *est.*)

- **Status 2026-10-28: done in code (renderer 0ffda36, 7110448); the full-session check by eye is open.**
  - Deleted through P4–P6: the legacy backend's FV paths (`loadModel`, the bridge, `sceneBackend`,
    `setNodeTransforms`, `setInverseBindMatrices`, `renderPrimitivesOfMesh`,
    `vertexSetOwnersOfMesh`, `mapFigure`, `Placement`, `addSun`); `buildGltf`, `compose` and
    `SceneMerger` are off the live path (the scene export keeps them); and, D3, mcp_scene's edit
    tools with what only they reached (`queueVertexUpload` and the live vertex copies,
    `appendSceneFile`, the frame stream's `/blob`, the edit-latency trace). `rebuildVulkanSceneInternal`
    and `eMergeAppend` stay for the frozen editor.
  - Docs: the renderer CLAUDE.md's invariants (P4), RENDERING_ARCHITECTURE.md's retained-scene
    section with the slot and side-table contract, the BLAS lifecycle and the sync order,
    developer.md's source map and stream-session sections, native/README.md, mcp.md,
    improvements.md (the three items done in code, not measured) and foundations-roadmap.md.
- **Entry:** P5; D3's deletions confirmed.
- **Deleted:** the legacy backend's FV code paths and `sceneBackend` for stream; FvHost's
  `loadModel` use; `buildGltf`, `compose` and `SceneMerger` from the live path (kept for export and
  tests); `vertexSetOwnersOfMesh` / `renderPrimitivesOfMesh` from the host API; mcp_scene's edit
  tools, `vk_gltf_add_scene` in retained sessions and the edit-latency trace (D3).
  `rebuildVulkanSceneInternal` and `eMergeAppend` stay while the frozen editor's `addSceneFromFile`
  uses them.
- **Docs:** the invariants were updated in P3a1 and P4; P6 removes the remaining legacy-on-FV text.
  RENDERING_ARCHITECTURE.md gets the full slot and side-table contract, the BLAS lifecycle and the
  sync order; developer.md the source map; native/README.md; improvements.md closes "Wearing an item
  reloads the whole scene", "Every composition builds every figure again", "Cameras, lights and empty
  props compose too" with their measured numbers; foundations-roadmap.md replaces the stale wear
  figures; tests/README.md.
- **By eye:** a full session in the app.

### P7: measured optimisations (S–M each *est.*)

- **Entry:** P5 (P6 not required); D16 decided on numbers.
- **Status 2026-10-28: done; each item measured.**
  - `blasCompactStatic` (renderer 8c528c3, on by default in 4a5054b; B56): five Khronos props on
    the harness scene, their 14 static BLASes 3.1 MB to 1.3 MB, the still the same (0.13/255
    mean), validation layers clean. `samples/heavyScene.fvscene` (Mirel and the Stylish Apartment
    Interior): the apartment's 98 static BLASes 65.0 MB to 26.5 MB (every BLAS 169 MB), the open
    (2.2 s) and the still (3.2–3.4 s) as without, the image within run-to-run noise (0.028/255).
    The Vulkan backend reads the compacted size once the building frame has retired, so the copy
    lands a few frames after the build, with one TLAS build.
  - `blasRefitsBeforeRebuild` (8c528c3): off. RTX bone drag (a 45° upper-arm swing) 54.24 ms a
    frame with a rebuild every 16 refits, 54.25 refit-only: nothing to win.
  - `residencyBuildBudgetMB`: not made. P5 builds only the new prims, and the whole-scene builds
    before it were at most 3.19 ms of GPU (hair, `20261027-174040-tlas-update`).
  - Geometry arenas and the tracker's sub-allocation accounting: not made. A whole session
    (figure, add-ons, outfit, hair, five props) creates 262 buffers in 2.1 ms in all, about 8 µs
    each, and VMA already pools their memory.
  - D16: decided. Retained's CPU transforms plus TLAS build drag as fast as legacy's GPU path or
    faster (above), and FV no longer reaches `TransformComputeVk`. The frozen editor's legacy
    scene keeps it, as it also takes that scene's DLSS motion snapshot; it goes with that backend.

Each ships behind a setting, then becomes the default after its measurement:
- geometry arenas on `BufferSubAllocator`, non-zero raster offsets (by eye: raster against RTX on
  every prop kind);
- compaction of static imported BLASes (`blasCompactStatic`), tracking the compacted allocation and
  freeing the original at retire (B56);
- periodic rebuild of refit-only deformers (`blasRefitsBeforeRebuild`), measured on `Path Trace
  (RTX)` after a pose far from the load pose;
- a per-frame BLAS build budget that spreads builds across frames (`residencyBuildBudgetMB`), only
  if P5's wear-frame GPU time asks for it (the scratch bound is already in P3a1);
- `GpuMemoryTracker` byte accounting for sub-allocations;
- decision D16: retire `TransformComputeVk` if the CPU path plus TLAS rebuild measures as fast on a
  prop and a bone drag.

---

## Existing bugs and traps

**Fix first** = a small fix on today's code in P0 or P1, with a test, before the rewrite.
**Absorb** = the design makes it impossible; the proof names the oracle or test that would fail if
it came back. **Defer** = a marker stays and it is off item 2's path.

| # | Bug or trap | Where | Disposition | Proof |
| --- | --- | --- | --- | --- |
| B1 | `{scene:true}` export mutates the live model: `setSceneCameras` moves a camera prop's node and nulls surplus cameras; `withoutSun` pops the sun so `applySun`'s guard ignores sun edits and an orphaned `RenderLight` becomes a white point light; generator, `syncExtensionsUsed`, `asset.version` | `FvHost::Impl::exportGlb`, `GltfRenderer::save`, `Scene::save` (critic (1)8–9, (3)1) | **Done 2026-10-27** (renderer 8897069: `Scene::saveCopy`, `writeSceneCameras`; `GltfRenderer::save` with an edit writes a copy). **Fix first P0c**: an FV-only `GltfRenderer::exportSceneCopy(path, edit)` saves a copy (`GltfRenderer::save` stays as the windowed File > Save); P1 fresh export from host state | export leaves the live model byte-identical |
| B2 | A geograft hiding a whole group → 0-count index buffer → VMA error → `NVVK_CHECK` `exit()` | `mesh::drawnTriangles`, `buildGltf`, `primitiveGeometryError`, `createVertexBuffers` (critic (3)5) | **Done 2026-10-27** (renderer eb05b8e). **Fix first P0c** (`primitiveGeometryError` rejects `indexCount == 0`); absorbed (empty submesh = no prim) | gtest; feed test with a fully hidden group (renderer a7b6d2f, `test_fv_figure_feed`) |
| B3 | The CPU animation fallback refits a stale or empty list | `SceneVk::uploadPrimitives`, `m_written` (critic (3)10) | **Done 2026-10-27** (renderer 5867a3f). **Fix first P0c**; not carried to retained (D11) | test of the written list |
| B4 | `updateInstanceFlagsCache`'s size-mismatch branch leaves TLAS flags stale | `SceneRtx::updateInstanceFlagsCache` | **Done 2026-10-27** (renderer 221d9d8). **Fix first P0c** (a pure instance-flag function); absorbed (per-material derived flags) | oracle checks every row's flags |
| B5 | A playing clip delays a host reconcile | `GltfRenderer::updateAnimation` | **Done 2026-10-27** (renderer 66881c3). **Fix first P0c** | by eye: dial while a clip plays |
| B6 | `appendSceneFile` replays `m_liveVertices` by ids that deformed-pose copies shift | `assignDeformedRenderPrimitives`, `appendSceneFile` | Absorb (no replay); legacy `// TODO:` | surviving prim slots never change (fuzz) |
| B7 | `rebuildVulkanSceneFull` and `rebuildSceneGeometry` drop live geometry (a model's first texture via `applyPendingTextureRebuild`) | renderer.cpp (critic (1)6) | **Done 2026-10-27** (renderer 7cbed88: `requeueLiveVertices` in every rebuild). **Fix first P0c**: `rebuildVulkanSceneInternal` replays `m_liveVertices` for modes that keep ids | by eye: bake a texture onto a dialled box figure |
| B8 | `syncTextureTail` decodes on the app thread, ignores `m_prefetched`, which is never emptied | `SceneVk::syncTextureTail` (critic (1)5) | **Done 2026-10-27** (renderer 008551a: `takePrefetched`, the tail clears the pool). **Fix first P0c**: claim from a `PrefetchPool`, expire it; absorbed by `TextureStore` | pool claim/expiry test |
| B9 | `scenefile`/`savefile` via `params.set`, and `vk_gltf_add_scene`, change the scene behind `FvHost` | `exposedParameters`, main.cpp, mcp_scene.cpp (critic (1)7, (1)12) | **Done 2026-10-27 for params** (renderer 3adb530, `fv::hostExposesParameter`); `vk_gltf_add_scene` waits for D3. **Fix first P0b** (a `parameterFilter` header): refused while `FvHost` is attached | filtered-list test |
| B10 | `FvMaterials::baked` uses `m_at.samplers`, possibly the next prop's sampler | `buildGltf`'s texture lambda, `baked` | **Done 2026-10-27** (renderer 8215823). **Fix first P0c** (always emit the figure's sampler); absorbed (`SamplerDesc` per reference) | feed test |
| B11 | Model export omits sheen and fields `writeModel` writes | `exportGlb` model branch | **Done 2026-10-27** (renderer 5187711, 0d2b30c: `fv::model::editedMaterial` for the scene and the export). **Fix first P0c** | export JSON test |
| B12–B14 | Stale camera `yfov`; hidden lights at intensity 0; taken-off items exported hidden; dialled IBMs with undialled vertices | compose parts, `applyLightShown` (critic (1)11) | **Done 2026-10-27** (renderer 48f3cab: the fresh export). **Fix P1** (fresh export) | export tests |
| B15 | `describeFigure` walks removed nodes and `stats` counts removed meshes; `hasTearFilm`, `textureRequests`, `irisDiscs`, `onRibbon` scan removed meshes | `FvView::describeFigure`, gltf_build.cpp (critic (3)2) | **Done 2026-10-27** (renderer 8215823 for the build's scans, 3782c5d for `describeFigure`). **Fix first P0c** | Box Figure wear + remove tests |
| B16 | Model labels `Node-i` from composed indices | `setSceneElementsDefaultNames` → `describeModel` (critic (1)10) | **Done 2026-10-27** (renderer 3782c5d: `describeModel` from the file's own model; model materials named from it too, see B61). **Fix first P0c, in FV code only**: `FvView::describeModel` labels unnamed nodes and materials from the prop's source index (`Node-<source index>`) and ignores the composed defaults. `setSceneElementsDefaultNames` stays: it runs in `parseScene` for every scene and its names reach windowed saves. Absorbed by the importer | `describeModel` test; import test |
| B17 | `sceneClear` reuses `p:1` | `Impl::sceneClear` | Keep (the app relies on it); handles are generational | handle tests |
| B18 | Every compose collapses selection to the prop root and resets the clip | `Impl::compose` | Absorb, with D5 | vitest, by eye |
| B19 | `primitivesChanged` is count-based | `parseScene` | Absorb; legacy marker | fuzz: a same-count replace rebuilds that prim's BLAS |
| B20 | Mid-frame BLAS rebuild on `m_loadPipeline` traced before it runs; `SceneRtx::destroy` without a wait | `updateSceneChanges_BlasRebuild` | Absorb (frame command buffer, retire queue); legacy marker | fake: builds recorded before the TLAS that references them |
| B21 | Trap, not a bug today: an incremental path that grew `m_ommGeometry` would leave `triangles.pNext` dangling (today it is assigned once to its final size before any `pNext` is taken) | `SceneRtx::createBottomLevelAccelerationStructure` | Absorb (stable per-slot storage, P3a2) | — |
| B22 | Refit scratch overflow once larger BLASes arrive | `SceneRtx::updateBottomLevelAS` | Absorb (scratch pool) | oracle I8 |
| B23 | `isAnimated` decides compaction scene-wide; editable sessions never compact; the compaction path traces pre-compaction addresses and never frees originals | `buildAccelerationStructures` | Absorb (per-prim flags; compaction P7) | oracle: deformables updatable, compacted never refit |
| B24 | `TransformComputeVk` count mismatches; out-of-range writes | `canUseGpuTransformPath`, `cmdSnapshotPrevObjectToWorld` | Absorb (capacity, hole skip) | oracle I13 |
| B25 | Selection-bitmask growth waits idle | `GltfRenderer::silhouette` | Absorb P3a | fake: zero waits |
| B26 | `PrevPositionsVk` keeps a stale copy on reuse at a constant count | `PrevPositionsVk::cmdCopy` | Absorb (init on allocation) | oracle I10 |
| B27 | Skip cache vs reallocated outputs; packed buffers sized once, assert only | `AnimationVk::dispatchAnimation` | Absorb | animation tests, oracle I12 |
| B28 | Emissive alias weights from build-time positions; ids dense | `uploadEmissiveTriangles` | Absorb (weights from current streams; rebuilt on any slot change) | oracle I6 |
| B29 | Raster binds at offset 0 | `Rasterizer::renderNodes` | Absorb (draw records from P1) | oracle: each draw's (buffer, offset) |
| B30 | ObjectID image written on frame 0 only; a change nobody reports is never drawn | `processPixel`, `updateFrameCounter` | Absorb (`SyncResult`) | oracle I9 on every sync |
| B31 | Alpha-hash seed is the instance slot, so slot order changes hair noise | `alphaHashU` | Accept; document order keeps parity in P3, one image-gate rebaseline in P5 | noted |
| B32 | Async picks and hover readbacks carry ids from earlier frames | `updateHoverState`, `updateClickPickState` | Absorb (generation + retire delay) | a pick on a reused slot is dropped |
| B33 | Host index caches stale between a structural change and the rebuild | `Impl::applyMesh` bounds checks | Absorb (handles; the feed runs before pump) | `fv_scene_map` tests |
| B34 | The drain-after-compose contract (drop vs double apply) | `Impl::compose` attach | Absorb (idempotent uploads, never drain) | a change applied twice gives the same bytes |
| B35 | `markSkinsBelowRtxDirty` O(nodes + Σjoints) per moved bone | gltf_scene.cpp | Absorb (precomputed map) | `dial:` line |
| B36 | `reconcileAnimationGpuState` consumes dirt before `updateSceneChanges` | renderer.cpp | Absorb (one change set, consumed once) | frame-contract test |
| B37 | Threaded editor paths mutate scene state off-thread | `addSceneFromFile`, `onFileDrop` | Absorb (owner-thread asserts); legacy only | debug assert |
| B38 | `remapTextureIndicesInValue` rebases every `"index"` key | `SceneMerger` | **Checked 2026-10-27:** the only `index` keys in the FV extensions are texture infos (`FV_materials_detail`); `FV_materials_subsurface`, `FV_materials_hair` and `FV_texture_flip_green` hold none (`figure/materials/lower.cpp`). **Check P0c**: no `FV_*` extension holds a non-texture `index` (the export assembler still merges) | export test with every FV extension |
| B39 | `sizesOf` never sets `micromaps` | fv_compose.cpp | **Done 2026-10-27** (renderer be9ab80: `sizesOf` replaced by `SceneMerger::offsetsOf`). **Fix first P0c** (export path) | `test_fv_compose` |
| B40 | Three `LowerOptions` builders, ribbon double-sided twice | `textureRequests`, `buildGltf`, `FvMaterials::attach` | **Done 2026-10-27** (renderer 8186a13: `build::requestOptions`, `LowerOptions::ribbon`). **Fix first P0c**: one helper | `test_materials`, `test_wardrobe` |
| B41 | Dead code | `SceneRtx::create`, `updateBottomLevelAS(cmd, const Scene&)`, `collectRenderNodeIndices`, `updateRenderNodeDirtyFromNodes`, second `clearSelection` | **Done 2026-10-27** (renderer b704da7; `updateBottomLevelAS(cmd, const Scene&)` kept, B3 uses it). **Delete P0c** | build |
| B42 | Doc drift: improvements.md ("`wear` ends in `rebuildScene`"; tangents said to be appended to `buffers[0]`, when `createMissingTangentsForModel` makes one buffer named "tangents" for the whole model with one `TANGENT` accessor per vertex-set group; "TLAS updated rather than rebuilt: fine"); RENDERING_ARCHITECTURE.md (mask, `primitivesChanged` attribution, "one sync path", missing host API, `m_uniquePrimitiveIndex`, "1–5 ms"); tests/README.md gaps; `parseScene`'s "first camera" comment; the `selectSceneNodeFromScript` comment | docs, comments | **Done 2026-10-28** (renderer b704da7: RENDERING_ARCHITECTURE.md, the camera comment; app 2026-10-27: improvements.md; the `selectSceneNodeFromScript` comment went with the gate in P0b; 2026-10-28: tests/README.md lists the figure viewer's own tests and how `pnpm renderer:test` runs them, improvements.md no longer calls the gone comment wrong). The "first camera" comment of `parseScene` is nvpro_core2's (tracked upstream), left as it is | — |
| B43 | `SceneEditor::addNode` without topological levels; `rebuildRenderNodesAndLights` touches primitives; `AnimationPointerSystem` shadow overwrites host edits; `createSceneFromDescriptor` skips `finalizeSceneSetup` resets; `sceneGeneration` not bumped on append | frozen editor | Defer; `// TODO:` markers | — |
| B44 | TLAS updated against NVIDIA guidance | `rebuildTopLevelAS`, `cmdUpdateTlasFromInstanceBuffer` | **Done 2026-10-27** (renderer a9e2a17: `tlasPolicy`; ef8b7bc: default `build`, D8). Measured on the harness scene (43 TLAS instances): `TLAS build` 0.018 ms under `update`, 0.067 ms under `build`, on a dial (same session, switched live, 2×60 frames each); the bone and prop drags run the same TLAS once a frame, 0.018 ms under `update` (10 frames each). **Fix first P0c** | `TLAS build` frame section on a dial, a bone and a prop drag; I20 for the `update` fallback |
| B45 | GPU AS build time outside every scope | `onRender` drain | **Done 2026-10-27** (renderer a5bdc3c: `drain load pipeline`; baseline-report `gpuBuildWaitMs`. Renderer fc7a201: `GPU BLAS build` / `GPU TLAS build` from timestamps in `buildAccelerationStructures`' command buffers, read in their completion callbacks; children of the drain in an automated run, baseline-report `gpuBlasMs` / `gpuTlasMs`). **Fix first P0a** | `drain load pipeline` scope, `GPU BLAS build` / `GPU TLAS build` lines |
| B46 | `wearBase` hop waits for the previous compose (20–100 ms) | pipeline-roadmap §7 | Absorb P5 | wear summary |
| B47 | The light-count change path pushes render-light indices into a glTF-index set (harmless) | `parseScene` (critic (2)) | Absorb | — |
| B48 | `walkThroughMaterials` counts a taken-off item's meshes as bounding | figure_wardrobe.cpp | **Done 2026-10-27** (renderer 8215823). **Fix first P0c**, in the lowering helper | Box Figure take-off test |
| B49 | Every geometry stream and index buffer staged in one unchunked append (> 256 MiB asserts) | `createVertexBuffers`, `updateAttributeBuffer` | **Done 2026-10-27** (renderer 01bb3ce: scene-sized appends through `appendBufferChunked`). **Fix first P0c** (`appendBufferChunked`, through a chunk planner over `CmdUploaderInterface`); absorbed | chunk-planner test (fake uploader) |
| B50 | `PathTracer::prepareFrame` idle-waits and compiles synchronously, headless, on a variant miss mid-session | renderer_pathtracer.cpp | Absorb: P3a2 for incremental edits (the `VariantCompileJob`, D15), P5 for structural ones; a scene replace keeps today's path through P4. **Incremental edits done 2026-10-27** (renderer 805af88) | variant-hitch timer; `test_variant_compile_job` |
| B51 | Cooked-texture eviction makes `ReuseKey` miss after an undo or re-wear | `TexCache::evict` | Accept (costs a decode); D9 open question | — |
| B52 | `pPrimitive` raw pointers dangle if `model.meshes` grows without a re-parse | `RenderPrimitive` | Defer (legacy only; the importer holds none) | — |
| B53 | The headless loop never drains the deferred-free queue: every `submitResourceFree` closure in a stream session waits for exit | `nvapp::Application::headlessRun` (nvpro_core2) | **Done 2026-10-27** (nvpro_core2 10fc20f; compile-checked, not run). **Fix first P0b** (D22): `freeResourcesQueue()` after `waitForFrameCompletion()`; offered upstream | debug drain counter; scene memory over ten wears; the fake's frame clock (I5, I16) |
| B54 | `SceneVk::createGeometry` / `destroyGeometry` neither rebuild nor destroy `m_sceneOmm`, so an `eGeometryOnly` rebuild attaches stale per-`renderPrimID` OMM linkage | gltf_scene_vk.cpp | Defer: legacy only, `// TODO:` in `createGeometry`; retained absorbs it (per-prim OMM storage) | — |
| B55 | `updateAttributeBuffer` overwrites an existing buffer without checking its size | `SceneVk::updateAttributeBuffer` | **Done 2026-10-27, differently** (renderer 01bb3ce): a too-small buffer refuses the write with a warning instead of being replaced, since nothing on that path rebuilds the BLAS that reads it. **Fix first P0c** (size check, recreate on mismatch); the retained side is absorbed by I3 | gtest over the extracted chunk planner |
| B56 | The compaction path's `trackBlasMemory` tracks the original BLASes, not the compacted copies | `SceneRtx::trackBlasMemory`, `buildAccelerationStructures` | **Done 2026-10-28 for the retained scene** (renderer 8c528c3): the backend tracks the compacted allocation and frees the original at retire; legacy's `trackBlasMemory` stays with the frozen editor | oracle I5 (no unreferenced live resource) |
| B57 | A stale `line ~1073` reference in a comment in `Scene::reconcileShadedNodesCache` (the renderer forbids line numbers in docs and comments) | gltf_scene.cpp | **Done 2026-10-27** (renderer b704da7). **Fix P0c** under B42 | — |
| B58 | `SceneMerger` does not rebase `KHR_animation_pointer` paths, `KHR_interactivity` graphs or the root `KHR_materials_variants` list, and stays the export assembler | gltf_scene_merger.cpp | **Done 2026-10-27** (renderer 48f3cab: `fv::composer::stripForFile`, `test_fv_compose`). **Fix P1** in the fresh export: stripped with a notice (D23) | export test: that content is stripped, with the notice |
| B59 | The `SceneSelection` event callback is installed inside `renderUI`, so gating `renderUI` would stop `NodeSelected` from filling `selectedRenderNodes` (mesh-pick mode, unobserved clicks, double-click) | `GltfRenderer::renderUI` | **Done 2026-10-27** (renderer ba25d79): installed once in `onAttach`; a stream host skips `renderUI` | selection-fill test; by eye: mesh pick outlines |
| B60 | Found 2026-10-27: the merger offset node lights by the `KHR_lights_punctual` JSON array, which lights made in memory (lamp props, the editor's Add light) never reach, so a GLB light composed after a lamp prop pointed at the lamp's light | `computeOffsets`, `remapAndAppendLights`, `remapNodeResources` | **Done 2026-10-27** (renderer be9ab80): offsets and node lights from `model.lights`, the JSON array rebuilt to match | `FvCompose.AModelsLightsFollowALampsLight`, `IndexRemappingTest.MergeAfterALightMadeInMemoryKeepsTheFilesLight` |
| B61 | Found 2026-10-27: a model prop's unnamed materials were named from the composed scene (`Material-<composed index>`), the key a scene file stores their edits under, so the edits could miss on restore once other props changed the composed order | `FvMaterials::attachModel`, `materialKeys` | **Done 2026-10-27** (renderer 3782c5d): named from the file's own model, `Material-<i>` for an unnamed one; a scene file saved earlier keys such a material by its old composed name | by eye: a GLB with unnamed materials, edited, saved, reopened with another prop added first |
| B62 | Found 2026-10-27: a retained sync overwrote render-node, prim and material rows, vertex streams, refitted BLASes and rebuilt the TLAS with nothing ordering those writes after the frames still in flight, which may read them (legacy's `AnimationVk` opens its dispatch with that barrier) | `rs::Residency::sync` | **Done 2026-10-27** (renderer 391ea53): `GpuBarrier::eFrameToWrite` at the top of each sync that does work | the fake reports a write into an earlier frame's buffer, BLAS or TLAS without it; every incremental residency test tripped it before the fix |
| B63 | Found 2026-10-27: `AnimationVk` skips a task whose inputs are unchanged, and a morphed skin reads the vertex buffers its morph writes in place, so a pose alone skinned the last skinned output again (imported GLBs with both; FV figures bake their morphs) | `AnimationVk::dispatchAnimation` | **Done 2026-10-27** (renderer 9b8cfd5): the morph runs whenever its skin does. Retained morphs into intermediates and never has the case | compile-checked; by eye: pose a GLB that is both morphed and skinned |
| B64 | Found 2026-10-27 (P3a review): a rebinding to a material another entity already draws left the instance's raster list and emissive triangles as they were | `Residency::syncStructure` | **Done 2026-10-27** (renderer 82a3f74): a rebinding marks the draw lists changed | `ARebindingToALiveMaterialMovesItsListsAndEmitters`; the fuzz rebinds |
| B65 | Found 2026-10-27 (P3a review): a texture's colour space was fixed by the first material to take it, so a map used as colour and as data was drawn wrong one way | `Residency::acquireTexture` | **Done 2026-10-27** (renderer 82a3f74): images and texture slots keyed by texture and colour space. Legacy makes such an image sRGB for every use; retained now reads the data use linear | `ATextureSampledAsColourAnywhereIsDecodedAsColour`; the oracle checks both directions |
| B66 | Found 2026-10-27 (P3a review): a held edit written on its retry did not rebuild the emissive table | `Residency::sync` | **Done 2026-10-27** (renderer 82a3f74) | `AHeldEditThatEmitsJoinsTheEmissiveTableWhenItIsWritten` |
| B67 | Found 2026-10-27 (P3a review): a variant built off the frame was installed only by a drawn frame, so on a converged still its held edits never appeared | `GltfRenderer::onRender`, `PathTracer::prepareFrame` | **Done 2026-10-27** (renderer 51f1fdb): a frame draws while a built variant waits | `VariantCompileJob.DoneMeansAResultWaitsToBeTaken`; by eye: add transmission with the optimal shader on and wait for the still |
| B68 | Found 2026-10-27 (P3a review): a bridge re-import shrank the variant to the re-imported features (a synchronous compile with a queue wait), and drew its frame without the dials | `GltfRenderer::syncRetainedScene` | **Done 2026-10-27** (renderer 51f1fdb): a re-import only grows the variant; the live copies are carried in before it goes resident | compile-checked |
| B69 | Found 2026-10-27 (P3a review): `buildTlas` passed `accelerationStructureBarrier` a destination mask its assert rejects (debug builds stop at the first retained TLAS build); `dispatchDeform` didn't flush queued uploads | `VulkanGpuBackend` | **Done 2026-10-27** (renderer e51f67c) | compile-checked; a debug build's first retained session |
| B70 | Found 2026-10-27 (P3b review): raster bound a deformed prim's base positions (`RetainedSceneVk::drawRecord`), so raster drew posed figures in their bind pose | `RetainedSceneVk::drawRecord` | **Done 2026-10-27** (renderer e51f67c) | by eye: a posed figure in raster with `sceneBackend=retained` |
| B71 | Found 2026-10-28 (first GPU run since P3a): a figure's submeshes share one tangent stream made over the triangles of those whose materials need tangents (the nails'), so the skin's vertices had w = 0, and the hit shader scaled the bitangent by w: measured skin black in RTX stills (the P3b import gave the skin no tangents and so never met it) | `finishTangent`, `getHitState` | **Done 2026-10-28** (renderer 4623867): +1 for an untouched vertex, the shader takes w's sign | `RetainedTangents.EveryVertexHasAHandedness`; the harness still |
| B72 | Found 2026-10-28 (test4, Camera 3): a scene's restored dials are set inside its wear, writing the body in place with no change, and the composition drained what was pending; the feed keeps the records it has, so the expression and the clothing's fit never reached the GPU (legacy rebuilt every mesh at a composition) | `FigureFeed::syncMeshes`, `Impl::compose` | **Done 2026-10-28** (renderer 0745019): a sync compares each kept mesh with the scene and feeds what moved; no drain at a composition | `FigureFeed.ASyncFeedsTheVerticesOfTheMeshesItKeeps`; test4 against legacy |
| B73 | Found 2026-10-28 (harness `--drags`, 4K, against legacy at 664b572): the raster dial drag ran at 20.8 fps against 40.2. Every step remade the tangents of each moving mesh on the app thread (`applyMesh` 25 ms a frame against 6) and uploaded all its streams, UVs and unchanged tangents included | `FigureFeed::moveVertices`, `Residency::uploadStreams` | **Done 2026-10-28** (renderer 74f8bd0): a live edit keeps the tangents and the frame loop makes them once the mesh has been still for 100 ms; a vertex edit uploads positions and normals, and tangents only when it set them. 41.3 fps, `applyMesh` 3–6 ms, GPU 13.2 ms (legacy 11.5); RTX dial drag 16.3 fps (legacy 14.7) | `FigureFeed.ADragsTangentsAreMadeOnceItStops`, `RetainedResidency.AVertexEditUploadsOnlyTheStreamsItWrote`; the harness drags |

---

## Testing without a GPU

### The seam

`rs::GpuBackend` is the only thing the residency layer calls; its header is Vulkan-free and handles
are opaque. It covers buffer create, upload, copy and retire; image create and texture or sampler
descriptor writes; BLAS create, build, refit, compact; TLAS create and build; deform dispatch;
previous-position copies; barriers; frame begin; and `waitIdle`.

- `VulkanGpuBackend` (`*_vk`) wraps `nvvk::ResourceAllocator`, `nvvk::FrameUploader`
  (`CmdUploaderInterface`, already abstract), `nvvk::AccelerationStructureBuilder` /
  `AccelerationStructureBuildData`, `SceneRtx::renderPrimitiveToAsGeometry`,
  `writeTextureDescriptorRange` and the deferred-free wiring.
- `FakeGpuBackend` (tests/common) keeps shadow bytes per buffer, the BLAS geometry snapshots
  (addresses, counts, content hash at build), TLAS rows and mode, the descriptor table, barriers and
  a simulated frame clock with N frames in flight that runs retire closures a frame cycle later,
  exactly as the fixed headless loop does (P0b). It counts `waitIdle` calls. Fake addresses come
  from `OffsetAllocator`; slot pools are the real `IDPool`s. It never touches `ResourceAllocator`,
  which needs a device.
- New sources must not include Vulkan-owning headers, or the hand-kept `TEST_SOURCES` list pulls
  device code into the test build.

### The residency oracle

`ResidencyOracle` walks `RetainedScene`'s CPU truth after **every** sync of every test and asserts
on the fake. It generalises `SceneVk::validateGpuSync`. It lands in P3a1 with the planning logic
(`scene_residency.cpp`) it observes; before that there is nothing for it to walk.

| # | Invariant |
| --- | --- |
| I1 | An active TLAS row s: slot s is live, its prim's BLAS is built and not retired, its geometry ranges are live; transform = world matrix; mask and flags = its material's. Holes are null rows with `kInvalidRenderNodeMapping` mappings |
| I2 | `instanceCustomIndex` = the instance's prim slot < 2^24 |
| I3 | `GltfRenderPrimitive` and `GltfRenderNode` bytes are right; addresses lie inside live ranges of sufficient size; refit only if the BLAS snapshot's addresses equal the current ones |
| I4 | Every material slot a live instance references is written, its span is written, and every span index names a texture slot whose descriptor was written in this batch or earlier |
| I5 | Nothing references a retired resource; a slot id returns to its pool only after its retire frame; no live resource is unreferenced (leaks) |
| I6 | Every emissive entry names live instance and prim slots of this frame, whose triangle data matches |
| I7 | Refit only with `ALLOW_UPDATE`, never on a compacted BLAS, never after an index-count or address change (those rebuild) |
| I8 | Scratch covers every build and refit in the batch, at the device's scratch alignment |
| I9 | Any emitted op ⇒ `changed`; a structural delta ⇒ raster invalidation and `resetFrame` |
| I10 | A new or reused slot's previous positions and previous transform are written the frame it appears |
| I11 | A group's instances stay pending until all its builds and textures are done, then appear in TLAS rows, raster buckets and the emissive table in the same sync, never in one without the others; from P5 its `after` fires on that event |
| I12 | Packed joint, normal and morph-weight offsets are in bounds |
| I13 | Every per-slot buffer's capacity ≥ HWM; addresses republished after growth |
| I14 | Drawers of one deforming mesh, and the submeshes of one mesh, share their stream ranges and are freed together |
| I15 | Sun and shadow light indices are valid |
| I16 | Zero `waitIdle` on the retained path outside scene replace and teardown |
| I17 | BLAS input alignment: vertex address to 4, index address to 4, instances to 16 |
| I18 | Texture-info spans don't overlap and stay below 65,536 |
| I19 | Each draw record's (buffer, offset) equals the prim's allocation |
| I20 | A TLAS UPDATE only with the same `primitiveCount` and the same per-row references as the previous build (the `tlasPolicy=update` fallback) |
| I21 | On a device that builds them, a prim's BLAS links its submesh's opacity micromap: one built from the record's inputs and shared by the prims that link it, the prim's micromap indices in a live buffer; the micromap outlives every BLAS that links it, and OMM presence is whether any prim links one |
| I22 | A deformed prim's rows and BLAS input name its drawer's outputs, which hold its mesh morphed at the instance's weights (else the mesh's) and skinned at the joint matrices now, computed on the CPU as the shaders do |

### The oracles and the headline test

1. **ResidencyOracle,** above (from P3a1).
2. **Incremental equals rebuild (the headline),** in three stages, each a phase's exit as soon as the
   layer it drives exists. A seeded fuzz applies random operation sequences: add and remove props,
   wear, take off, geograft toggle, hide, reparent, reorder, duplicate, material edit, texture swap,
   vertex edit, light add, clip add, clear.
   - **2a (P2):** store-level. The ops are `RetainedScene` and feed ops; after each step the store is
     compared with a fresh store built from the same final state.
   - **2b (P3a1):** residency on the fake, driven by store ops, incremental against fresh.
   - **2c (P5):** the same through `fv_scene_map` host ops.

   From 2b on, after each step it builds a fresh store from the same final state and compares the
   two residencies **as multisets keyed by owner tag**: geometry bytes, material bytes, instance transforms, flags and masks, texture
   identities, light packing, emissive set. Slot numbering may differ; content may not. The same run
   asserts that surviving handles keep their slots, that every op makes the next sync report
   `changed` with the right invalidation bits, and zero idle waits. A failing seed is a regression
   test.
3. **Import parity.** `scene_import_gltf(model)` against `nvvkgltf::Scene::takeModel(model)` (CPU, already
   in the test build), compared as multisets of (world matrix, shade bytes via `MaterialCache`,
   geometry bytes, tangents, skin joints, lights) per drawn item; in document-order mode, compared
   index for index. Fixtures: `smallModel` (test_fv_compose.cpp), `deform/two_groups_skinned.gltf`,
   the generated glTF 2.1 fixtures, the sample assets when present. The output lists `GTEST_SKIP`s,
   and the new tests don't depend on sample assets, because skips pass quietly.
4. **Feed parity.** The Box Figure (`tests/figure/data`) dressed, posed, dialled, with a geograft
   hidden: `fv_figure_feed` against `buildGltf` → `parseScene`, plus `checkFeed`.
5. **Feature parity.** `RetainedScene::features()` == `detectSceneFeatures(export(scene))` after
   random material edits.
6. **Animation parity.** Joint matrices and clip evaluation against
   `AnimationSystem::computeSkinning` / `updateAnimation` at sampled times. It is CPU-only, so it
   can't see a GPU layout slip in the packed normal matrices; P3b's stride `static_assert` and debug
   readback, and the lavapipe skinning dispatch if D13 is taken, cover that.
7. **Tangent parity.** A recompute over the changed vertices' one-ring equals a full
   `simpleCreateTangents`, bit-exact (on a body dial the one-ring is the whole mesh, so this also
   covers the pool's full recompute).
10. **Bridge parity (P3a1–P3b).** After every `SceneEditor` op on a fixture, the scene the
   `LegacyDirtyBridge` produced equals a fresh document-order import of the legacy model.
8. **Host addressing.** `fv_scene_map` on legacy (P1), then retained (P4): every upload reaches the
   prims holding its mesh's bytes; every instance's pick maps back to (prop, node, `m:i`).
9. **Export round trip.** `import(export(scene))` matches the scene; the scene is unchanged by
   export (const API); no sun, current lens, real light intensities, no removed items.

### Tests added, ported, deleted

- **Added:** `test_retained_handles`, `test_retained_scene` (world matrices against
  `Scene::updateNodeWorldMatrices`), `test_retained_fuzz`, `test_retained_residency`,
  `test_retained_import`, `test_retained_export`, `test_retained_materials` (spans, repack, the
  uint16 error), `test_retained_textures` (acquire order, sRGB agreement with prefetch, retire before
  reuse), `test_retained_animation`, `test_retained_tangents`, `test_upload_runs`,
  `test_fv_scene_map`, `test_frame_contract`, `test_legacy_bridge`, `test_parameter_filter`,
  `test_prefetch_pool`, `test_upload_chunks`, `test_instance_flags`, `tests/figure/test_figure_feed`;
  a fixture-log test for `scripts/baseline-report.py`; benchmarks `BM_RetainedImport`,
  `BM_FeedFigure`.
- **Kept** (legacy, frozen editor): `test_dirty_flags_and_render_nodes`, the 2.1, uid,
  interactivity, editing and remapping suites, `test_tangents` (plus an importer twin),
  `test_compute_animation`, `test_material_cache` (plus span tests), the merge tests in
  `test_error_paths`.
- **Kept as export tests:** `test_fv_compose` (the composer is the export assembler), the
  `buildGltf` tests in `test_scene_load` and `test_wardrobe` (with feed twins), `checkBuild`.
- **Deleted:** only tests of code deleted in P6; none assert `Placement` or
  `vertexSetOwnersOfMesh` today, because the host code is untested.
- **App (vitest):** clip ids, the `currentClip` fallback in `exportSequence` and `ExportDialog`,
  structural edits during a sequence export (D19), take-off timing, job end with a slow morph flush; `test/undo/*`, `test/native/*`, `test/scene/*` stay green.

### What stays manual

The user checks by eye, per phase, as listed above; the handover names what to look at and where.
Renders (`tests/render/*.py`), `pipeline-baseline.py`, A/B builds and crop sheets only on request.
GPU-free tests can't see Vulkan synchronisation errors: the mitigation is the validation layer in a
debug build during the by-eye checks of P3a, P3b (with the retire stress setting) and P5, with the
legacy-accessor debug check on. A lavapipe (`USE_SOFTWARE_VULKAN`) gtest that runs the fuzz's first
50 steps on `VulkanGpuBackend` and reads buffers back, plus one skinning dispatch compared with
`AnimationSystem::computeSkinning`, path tracer only, is offered, not assumed (D13).

---

## Measurements

**Rebaseline first (P0a).** The current numbers come from different scenes and runs and don't add up:

| Number | Value | Source |
| --- | --- | --- |
| Hair wear, render thread with the compose | about 310 ms (was about 600) | pipeline-roadmap.md §7 |
| Hair wear wearBase + commit | 136 ms (wearBase 20, commit 116; 26–28 in earlier runs) | pipeline-roadmap.md §7 |
| Outfit wear, render thread (wearBase + commit) | 56 ms | pipeline-roadmap.md §7 |
| `loadModel` on nativeTest.fvscene | about 0.25 s | improvements.md |
| `buildGltf` with hair | 38 ms | improvements.md, Done |
| Outfit `loadModel` | 81 ms prefetched (375 cold); 124 ms warm in another run | pipeline-roadmap.md §7; improvements.md, Done |
| `merge` / `tangents` per wear | 5–13 ms / 6–24 ms | improvements.md |
| AS update, deforming frame / bone drag | 1.0 ms / 0.33 ms (0.8 ms in another run) | pipeline-roadmap.md §6; improvements.md, Done |
| Scene GPU memory | 483.3 MB (561.5 at phase 6's start) | pipeline-roadmap.md §6, phase-end runs of 2026-10-25, the harness scene with the wardrobe as it was then; the 922.5 MB in improvements.md (Done, "One set of vertex buffers per mesh") is from before |
| Hair wear, worker | about 1.5 s (cached read 149 ms, bind about 500, strands 335); 1.84 s wall | pipeline-roadmap.md §7, phase end |
| GPU BLAS/TLAS build after a wear | GPU BLAS build 1.08 ms (figure) / 1.34 (lashes) / 2.15 (outfit) / 3.19 (hair), GPU TLAS build 0.036–0.067 ms; every compose rebuilds every BLAS, so each line is the whole scene so far. The drain around them 13–49 ms | run `20261027-174040-tlas-update` (`--drags --skip-raster`, 4K) |
| Scene sizes (render nodes, instances, BLASes, texture infos, scratch) | never recorded | — |

**What to collect** through `[fv-time]` and the GPU profiler, on the harness scene
(`samples/nativeTest.fvscene`: Mirel, the G9 add-ons, the SITB outfit, the strand-hair bob; the
harness builds it through the host's commands): per wear (add-ons, outfit, hair) wearBase, commit,
compose total and children, the drain, `GPU BLAS build` and `GPU TLAS build`, the frame-time of the
frame after; the per-compose counts line; figure add, model add, camera and light add,
remove, reparent, reorder, duplicate; scene open with a `[fv-time] compositions N` counter; the
steady state (`dial:` line, `Live edit reconcile`, `AS update`, `TLAS build`, `GPU transform + TLAS
update`, pose-drag timers, `emissive rebuild`), which must stay flat; scene and RT memory from the
`Scene: … GPU memory` line, and its peak in P3a1 (one backend only). A heavier scene (three dressed
figures) shows the multi-figure saving; the owner provides or approves one (D18).

**Keeping `scripts/baseline-report.py` working.** `load_metrics` matches depth-0 blocks named
`compose …` whose label contains `Wearing`/`Adding`, finds children by exact name
(`buildGltf wait`, `merge`, `loadModel`, `tangents`, `BLAS record`, `TLAS record`, `attach`,
`parseScene`), reads the `textures:` line, and skips missing keys silently.
- Keep the outer `fv::timing::Scope("compose " + label)` around the structural apply in every phase,
  with the same labels. Old and new runs stay comparable.
- Keep a child's name while its code exists; remove it with the code. New children: `feed`,
  `upload`, `AS record`, `retire`; `attach` keeps its name. The `textures:` line stays.
- New depth-0 blocks: `drain load pipeline` (P0a; reads 0 in retained sessions, which never enqueue)
  and `residency sync` for the frame that makes a group resident, paired with the preceding compose
  block as `residencyMs`. `scope_blocks` hands a depth-0 line every pending indented line, so these
  render-thread blocks would swallow the children of a wear still running on a worker (bindToSurface,
  strand directions, parse), the trap its `commitWear` / `wearBase copy` special case exists for.
  Both join that special case with their own named child set (the drain's is `GPU BLAS build` and
  `GPU TLAS build`; done for the drain).
- The `textures:` stats line is emitted inside `createVulkanScene`, under `compose`. Once the texture
  store decodes in the sync, the line is emitted from the structural apply inside the `compose` scope
  with counts handed back by `TextureStore`, so `load_metrics` keeps finding it (or it reads it from
  the paired `residency sync` block).
- `renderThreadMs` becomes wearBase + commit + compose + drain + residency sync, because P4 and P5
  move the upload and AS recording out of the compose scope into the `onRender` sync; the old formula
  stays as `renderThreadMsLegacy`, so old and new runs compare like for like and the P4/P5 savings
  aren't inflated by work that merely moved.
- `load_metrics` gains the new keys **in the same change** as the renderer scopes; old keys stay
  readable for old runs. A fixture-log test covers an interleaved worker wear.
- A report self-check warns when a wear block has no following compose block, or a compose block has
  none of the known children (today a renamed scope just vanishes).
- `baseline-gate.py` `MEASURES` gains `load.<slug>.renderThreadMs` (today only
  `scene.loadWithAddOnsS` gates a load; wears are ungated). The image gate (`IMAGES`, 0.3/255) is
  rebaselined once, in P5, after the by-eye checks, with the reason written down.
- The profiler sections the harness lists (`PT_TIMERS`, `RASTER_TIMERS`, `*_DRAG_TIMERS`:
  `SyncTopLevelAS`, `AS update`, `Live vertex edits`, `Live edit reconcile`, `Morph or Skin`,
  `Update animation`, `Snapshot prev positions`, `GltfRenderer::updateSceneChanges`, and from P0a
  `TLAS build` and `GPU transform + TLAS update`) keep their names on the matching steps of the new
  sync, or the lists change in the same commit. One-shot work (the load-time builds) never goes into
  these lists: `vk_gltf_measure` samples steady frames and errors on a timer that doesn't run.
- `fv::timing` depth is per thread (`scope_blocks` relies on it); the new scopes stay on the app
  thread or workers exactly as before.

**Expected effect by phase** (all *est.*, each confirmed by the next measurement):

| Phase | Hair wear, render thread (about 310 ms today) | Other |
| --- | --- | --- |
| P0 | ±0 | TLAS build +0.05–0.3 ms on changed frames; trace no longer degrades after prop moves; `renderUI` gate −0.5–3 ms CPU per stream frame (improvements.md's estimate); scene memory stops growing with each composition once deferred frees run (P0b) |
| P1 | ±0; the scene export costs a figure build per figure on the app thread (est. 38–40 ms with hair), seconds if D21 picks `forFile` | — |
| P3a / P3b | ±10% (same work, new code); goal: no regression | AS GPU time visible; models-only `scene buffers` slightly lower (fewer buffers); peak memory no higher than legacy (one backend) |
| P4 | −60 to −150 ms by `renderThreadMs` (no `buildGltf` wait, `merge`, `parseScene`, `tangents`; still a full GPU re-upload) | adding a lamp to three dressed figures no longer pays three `buildGltf`s |
| P5 | compose part about 150–250 → about 10–40 ms; the wear becomes about wearBase + commit (about 140 ms hair, 60 ms outfit) | a lamp, camera or remove under 5 ms; scene open 0 compositions; GPU builds only the new prims |
| P7 | small: allocation count, static BLAS memory (compaction, est. a sizeable fraction; NVIDIA gives no single number), trace speed after long deforming sessions | — |

The worker half of a wear (parse, bind, strand directions: about 1.5 s for the hair,
pipeline-roadmap.md §7, phase end) is untouched, so a wear's wall time falls less than its
render-thread stall. Reports should say so.

---

## Risks

- **Two backends for several phases.** Mitigation: `SceneGpuView` is all the renderers see; legacy is
  untouched below it; only one backend owns GPU resources per session; the A/B is a setting through
  P3b; legacy leaves the FV path at P4 and its FV code at P6.
- **Two CPU truths in P3a–P3b.** The host still edits the legacy scene while retained draws.
  Mitigation: the legacy scene is the only mutation API, the `LegacyDirtyBridge` consumes its dirt
  once per frame before any legacy consumer, the legacy GPU consumers are bypassed, and oracle 10
  checks the bridge against a fresh import.
- **Retirement that never runs.** Headless sessions held every deferred free until exit (B53); a
  design that retires through that queue would pass on the fake and leak on the real app.
  Mitigation: P0b's drain first, measured; the fake's frame clock mirrors it.
- **Legacy-scene gates nobody listed.** `onRender` draws nothing without a valid legacy scene, and
  many paths no-op. Mitigation: P1's inventory, the debug accessor check from P3a1, P4's grep exit
  and its by-eye check of a stream session with no legacy scene.
- **Content retained can't take, from P4.** Mitigation: OMM on retained in P3a2; the rest imported
  degraded with a notice (D23), with one importer test per extension.
- **Two producers of figure geometry** (the feed live, `buildGltf` for export) drift apart.
  Mitigation: one lowering helper; feed parity and `checkFeed` against `checkBuild` in the suite.
- **Slot reuse:** stale picks, emissive bias, DLSS smear. Mitigation: generations, retire delays,
  same-frame emissive rebuild, I5/I6/I10, the retire stress setting in P3b.
- **Raster-only bugs** (offsets, a recording not invalidated) while RTX looks right. Mitigation:
  I19, the `SyncResult` bits, raster checks in every by-eye list.
- **Silent BDA errors** (a wrong range or a freed one) that validation can't see. Mitigation: the
  oracle, a debug address → range map in `VulkanGpuBackend`, the validation layer during by-eye
  checks.
- **Big single-frame uploads and builds** (a hair item, a scene replace). Mitigation: chunked
  staging; scratch bounded from P3a1 as legacy bounds it today; the wear-frame GPU time measured in
  P5; the P7 per-frame budget with groups that activate whole.
- **Variant compiles mid-session** (OMM, optimal mode). Mitigation: grow-only variants and the
  `VariantCompileJob`, which holds no live state, with the group pending (D15); measured in P3a2.
- **The export changes content by accident.** Mitigation: D21, the live `BuildOptions`, the export
  JSON diff against today's.
- **Texture-info fragmentation** on huge scenes. Mitigation: repack once, then a hard error.
- **Hidden reliance on load side effects** (camera to scene cameras, firefly clamp, ground, sky, clip
  reset). Mitigation: `finalizeSceneSetup` split into "scene replaced" and "content changed" hooks,
  each side effect assigned (consumer table).
- **Job timing.** Faster jobs could expose the app's `settle` guesses. Mitigation: job-end order
  tests; the guesses only get safer as work gets faster.
- **Image-gate noise:** slot and light order change sampling. Document order keeps P3 pixel-equal;
  one deliberate rebaseline in P5.
- **Size.** XL overall, multi-week *(est.)*. Every phase ends with a working renderer, so the work can
  pause after any of them.
- **The frozen boundary.** D1 moves code out of `ui_renderer.cpp` (moving only); the editor keeps
  legacy unless the owner retires it.

---

## Decisions for the owner

| # | Decision | Recommended |
| --- | --- | --- |
| D1 | Move every FV-reached runtime function out of frozen `ui_renderer.cpp` into `src/renderer_selection.cpp`, install the `SceneSelection` callback once in `onAttach`, put `focusOnSelection` behind a windowed-only hook; gate `renderUI` in stream sessions; add the scene-upload shaders and the new file names to the "Scene and upload" Own row; classify the unlisted files in fork-boundary.md (`gltf_material_cache`, `gltf_camera_utils`, `gltf_image_loader`, `gltf_create_tangent`, `gltf_compact_*`, `gltf_version`, `gltf_animation_pointer`, `undo_redo`, `hover_picker`, `timeline_pipeline`, `gpu_memory_tracker`, `staging_config`, `ies_profile`, `settings_registry`, `main.cpp`), external assets to Freeze, `sky_sun.cpp`'s lookup allowed to change, `mcp_timing`'s tools a harness contract | Yes, in P0b **Signed off 2026-10-27.** |
| D2 | Material payload: `tinygltf::Material` in the record until item 8, or an owned struct now | glTF payload **Signed off 2026-10-28: as recommended.** |
| D3 | mcp_scene's edit tools and `vk_gltf_add_scene` in retained sessions: delete, or port to owner tags; and the edit-latency trace only `vk_gltf_edit` feeds | Refuse in retained sessions from P3a1, delete in P6 with the trace (the app never passes `--mcp`; the harness uses only `mcp_timing`) **Signed off 2026-10-27: refuse in retained sessions from P3a1, delete in P6.** |
| D4 | Clip ids: stable session numbers with protocol 9, or keep composed indices | Stable numbers **Signed off 2026-10-28: as recommended.** |
| D5 | Selection across structural edits: keep the node, or collapse to the prop root as today | Keep **Signed off 2026-10-28: as recommended.** |
| D6 | Auto ground: re-evaluate on structural changes only, or also on dials and pose | Structural only (today's observable cadence) **Signed off 2026-10-28: as recommended.** |
| D7 | Bounds: morphed, unskinned base as today, or skinned | As today **Signed off 2026-10-28: as recommended.** |
| D8 | TLAS policy: always BUILD with an `update` fallback setting that keeps `anyActiveStateChanged` | BUILD, from P0c **Signed off 2026-10-27: measure BUILD against UPDATE first, then set the default.** Measured 2026-10-27 (B44); the default is `build` since renderer ef8b7bc. |
| D9 | Taken-off items and removed props: free meshes and materials at retire, or park them by a content key a re-wear reproduces (item rel + geometry options + figure revision); textures on a byte-bounded grace list either way; and whether textures key on the cooker's entry key | Free at retire, textures on the grace list, keep `ReuseKey`; content-keyed parking with item 6 **Signed off 2026-10-28: as recommended.** |
| D10 | The legacy backend's life (off the FV path at P4, its FV code deleted at P6, kept for windowed sessions until the editor is retired) and the renderer CLAUDE.md invariant text, changed in P3a1 ("derived", "share resources") and P4 ("editing … undoable") | Decide before P3a, as stated **Signed off 2026-10-27.** |
| D11 | The CPU skin/morph fallback: fixed on legacy, not carried to retained; or deleted with its frozen UI toggle | Not carried. **Signed off 2026-10-28: as recommended.** |
| D12 | Tangent algorithm: `simpleCreateTangents` for parity with `strandRotation`, or MikkTSpace (a look change) | `simpleCreateTangents` **Signed off 2026-10-28: as recommended.** |
| D13 | A lavapipe gtest for `VulkanGpuBackend` | Owner's call **Signed off 2026-10-27: no; the fake backend only.** |
| D14 | BLAS per prim (kept), or per mesh with a `GeometryIndex()` shader change later | Per prim **Signed off 2026-10-28: as recommended.** |
| D15 | Variant activation: grow-only variants mid-session, a `VariantCompileJob` (an immutable snapshot compiled on a worker that never touches `Resources`, installed at frame top with no queue wait) with the group pending | Yes **Signed off 2026-10-27: yes, a `VariantCompileJob` on a worker.** |
| D16 | Retire `TransformComputeVk` after P7's measurement | Decide on numbers **Signed off 2026-10-28: decided on P7's numbers.** Decided 2026-10-28 (P7): FV no longer reaches it; the frozen editor keeps it until its legacy backend goes. |
| D17 | Widen texture-info slots to `uint32` (`GltfShadeMaterial` layout change) | Defer until the limit is hit **Signed off 2026-10-27: defer until the limit is hit.** |
| D18 | A heavier benchmark scene (three dressed figures) | Yes **Signed off 2026-10-28: as recommended.** |
| D19 | Block structural commands during a sequence export | Yes **Signed off 2026-10-28: as recommended.** |
| D20 | A `pnpm renderer:test` script in the app | Yes, first thing in P0a **Signed off 2026-10-28: as recommended.** |
| D21 | The scene export: renderer-faithful as today (live `BuildOptions`, FV extensions), or a file for other tools (`forFile`, a job of seconds) | Renderer-faithful **Signed off 2026-10-27.** |
| D22 | Drain the deferred-free queue in nvapp's headless loop (a small nvpro_core2 change, offered upstream) | Yes, in P0b **Signed off 2026-10-28: as recommended.** |
| D23 | FV content retained can't take, from P4: import degraded with a notice (OMM supported from P3a2; interactivity and animation pointer dropped; default variant; external assets as `readModelFile` gives them), or keep a legacy FV path alive through P5 (a reverse bridge from handles to the legacy scene) | Degraded import **Signed off 2026-10-28: as recommended.** |

---

## Out of scope, and the hooks later items need

**Out of scope:** the windowed editor on the retained scene; `KHR_interactivity`, animation
pointer, non-default variants and glTF 2.1 external assets on retained (legacy only; FV imports them
degraded, D23); partitioned or cluster AS,
async-compute builds, position fetch; fastgltf, tinygltf v3; FBX, VRM, USD importers; several clips
playing at once; GPU morphs and subdivision; the figure-library un-remove and cheap figure
duplication; texture streaming; Poser Generation 4 figures; items 1, 5, 8, 9, 10a and 13.

| Later item | Hook this plan leaves |
| --- | --- |
| **4. Figures on the GPU** (morph deltas, subdivision, TriAx) | `MeshRecord` separates base streams from drawer output streams; a deform stage list per drawer (morph → subdivide → skin → tangents → refit); a storage category for resident deltas; `SkinRecord::kind` for a TriAx or DQ shader with more than four influences; the feed can send weights instead of vertices; `DforceGpu` can write a base range directly; `verticesWritten` per drawer drives refits and motion |
| **6. Command journal** | Every retained mutation goes through one typed, app-thread API with an observer; ops are deterministic given payloads; handles never reach the wire and are never reused with the same generation; meshes and materials can be parked under a content key (item rel + geometry options + figure revision) so the inverses of remove and take-off become cheap, with `Figure::restoreItem` |
| **7. Importers in their own process** | `ImportPackage` is plain data (streams, glTF material JSON, texture keys, skins, clips, node template, source tables), serialisable across a process boundary; the glTF importer is its first producer |
| **10. Texture residency under a VRAM budget** | `TextureStore` owns refcounted slots, the grace list and an LRU; materials reference slots, so an image can change under a stable descriptor slot as mips stream; a per-slot `minLod` is the next field |
| **11. Timeline** | Stable `ClipId`s with owner tags; a `ClipPlayer` per clip writing entity TRS; per-prop playback is a small step |
| **12. Geometry at scale** | Persistent instance slots, allocated in per-prop ranges where `IDPool` allows; TLAS row ops carry the owner prop as a partition id; the TLAS builder sits behind `VulkanGpuBackend::buildTlas`, so a partitioned builder can replace it on NVIDIA |

---

## Where this comes from

- **Read:** the renderer at 41c17d2 (`src/renderer*.cpp`, `src/gltf_scene*`, `src/fv_*`,
  `src/mcp_scene.cpp`, `src/staging_config.hpp`, `shaders/update_render_instances.comp.slang`,
  `shaders/gltf_scene_io.h.slang`, `figure/`), nvpro_core2 (`nvvk` acceleration structures,
  `BufferSubAllocator`, `nvutils::IDPool`, `OffsetAllocator`, `nvapp` headless loop), and daz-viewer
  (`src/lib/actions.ts`, `src/lib/undo`, `src/lib/native`, `src-tauri/src/texcache.rs`,
  `scripts/baseline-report.py`, `docs/`), through twelve investigation reports and a completeness
  critic whose settlements override them. The claims this plan relies on were checked again in the
  code while writing it, including the idle-wait inventory, the transform pass's hole behaviour,
  the raster binds, the unchunked uploads, the TLAS row source, the `onUIRender` order, the variant
  key and `exportSequence`'s fallback. A review pass then checked its corrections in the code:
  `createMissingTangentsForModel`'s one buffer, `parseScene`'s order, nvapp's headless loop (no
  `freeResourcesQueue`), the deferred-free wiring sites, `onRender`'s empty-scene gate, the
  `SceneSelection` callback inside `renderUI`, `PathTracer::startAsyncCompile`'s capture, the TLAS
  profiler sections, `scope_blocks`, `exposedParameters`, the app's renderer launch arguments and
  both clip-fallback callers.
- **NVIDIA and engine practice:** "RTX Best Practices" (2019) and "Best Practices for Using NVIDIA
  RTX Ray Tracing (Updated)" (2022) for TLAS rebuilds, BLAS compaction and periodic rebuilds;
  Unreal's GPU Scene (persistent primitive index with holes, per-frame TLAS rebuild), Hydra's change
  tracker and sync order, Cycles' offset-then-BLAS-then-TLAS order and its repacking cost, Falcor's
  update flags, as summarised in the research report.
- **Measured,** by others and not in this work: the hair wear's about 310 ms render thread, its
  wearBase and commit, the outfit's 56 ms and `loadModel` 81 ms prefetched
  ([pipeline-roadmap.md](pipeline-roadmap.md) §7); `loadModel` about 0.25 s, `buildGltf` with hair
  38 ms, outfit `loadModel` 124 ms warm, `merge` 5–13 ms, `tangents` 6–24 ms, AS update 0.8 ms on a
  bone drag, AS update 0.33 ms after skipping untouched sets and an earlier 922.5 MB of scene GPU memory
  ([improvements.md](improvements.md)); AS update 1.0 ms on a deforming frame and 483.3 MB of scene
  GPU memory at phase 6's end (pipeline-roadmap.md §6); the hair wear's worker at about 1.5 s
  (§7). The 1.35 s / 1.1 s wear figures in [foundations-roadmap.md](foundations-roadmap.md) are
  stale.
- **Estimated:** every size, every saving in the expected-effect table, the TLAS build cost, the
  wear frame's GPU spike, texture-info usage per figure, capacity minimums, block sizes, the
  tangent settle window and the fuzz op count. None of it was built, timed or rendered.
