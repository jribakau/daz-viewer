# Importers in their own process: plan (2026-10-28)

Item 7 of [foundations-roadmap.md](foundations-roadmap.md). Builds on the retained scene
([retained-scene-plan.md](retained-scene-plan.md)), whose hooks table asked for import data that
can cross a process boundary. Decisions are marked **I1–I9**; none is signed off yet.

**Status:** not started; at the bottom of the backlog since 2026-10-30.

## The plan in one page

Today the renderer reads glTF, GLB and OBJ itself, on a load worker. A file that crashes tinygltf,
tinyobjloader or the meshopt decoder takes the renderer down, with the scene in it. Nothing reads
FBX, VRM, USD or Alembic, so most downloadable assets (Mixamo, game stores, Sketchfab's FBX) don't
open.

The plan puts every file read in a separate executable, `fv_import`, that the renderer starts per
file. It reads the source, checks it, and writes a normalised GLB into a cache. The renderer then
opens only GLBs that `fv_import` wrote or passed, through the path it has now. A crash, a hang or
runaway memory in a bad file ends that process: the load fails with a notice, and the scene stays.
FBX comes first through ufbx, then VRM. USD and Alembic are later items with their own decisions.

| Phase | What | Size *(est.)* |
| --- | --- | --- |
| **I0** | `fv_import` for today's formats (glTF, GLB, OBJ); the renderer starts it per file, with limits and a cache | M |
| **I1** | FBX through ufbx: meshes, materials, textures, skins, blend shapes, animation | L |
| **I2** | The app: FBX and VRM in Open, drop and the samples list; format labels | S |
| **I3** | VRM: `.vrm` as GLB, MToon lowered to PBR, VRM 0.x turned to face +Z | M |
| **I4** | USD, if signed off (I6): a TinyUSDZ prototype first | XL |
| Later | Alembic with the timeline (item 11); fastgltf on numbers (I8) | — |

## What the code does today

- **Reading.** `fv::composer::readModelFile` (fv_compose.cpp) reads `.gltf` and `.glb` with
  tinygltf, images kept as bytes (the renderer decodes them), and `.obj` with tinyobjloader,
  converted by `TinyConverter` (tinygltf_converter.cpp). A file using `EXT_meshopt_compression` is
  read again through `nvvkgltf::Scene::load`, which unpacks it.
- **Where.** `FvHost::Impl::importModel` (fv_host_scene.cpp) runs `readModelFile` on a `loaders`
  worker inside the renderer process, then on the app thread adds a model prop holding the
  `tinygltf::Model` (`Prop::model`, shared by duplicates) with `path` and `format` ("glTF" or "OBJ").
  `fv_host_figure.cpp` routes `.gltf`, `.glb` and `.obj` there. A `.nif` (a Skyrim SE outfit) goes to
  `wear()` and is parsed in-process (`figure/nif/`); anything else is a DAZ file.
- **Into the scene.** `rs::importGltf` (scene_import_gltf.cpp) feeds the model into the retained
  scene at each composition: entities per node, meshes with morph targets (`targets`, `weights`),
  skins (`JOINTS_0`/`WEIGHTS_0`), materials over one texture table, lights, cameras, node-channel
  clips. Content it doesn't take is left out with a notice (D23).
- **Held after.** The `tinygltf::Model` stays the model's asset: the GLB export, the Material
  panel's edits of a model (`fv::model::editedMaterial`, edits keyed by material name), the scene
  file's model part and a duplicate all use it. No `ImportPackage` was built; `importGltf` reads
  the model directly.
- **The app.** `MODEL_EXTENSIONS` (src/lib/actions.ts) lists duf, dsf, gltf, glb, obj and nif; Open,
  drop and the samples list (`samples/`) filter on it. The renderer starts no processes; the app
  starts the renderer (src-tauri/src/native.rs) and the texture server.
- **Samples.** `samples/fbx/Samba Dancing.fbx` (3.6 MB, a Mixamo character with a dance) is on
  disk, untracked. There is no VRM, USD or Alembic sample.

## Target

```mermaid
flowchart LR
  app["App: Open / drop / scene file"] -->|"load {path}"| host["Renderer: FvHost"]
  host -->|"start, per file<br/>(job object: memory, time)"| imp["fv_import.exe<br/>ufbx · tinygltf · tinyobj · meshopt"]
  imp -->|"normalised GLB<br/>+ report JSON"| cache[("imports cache<br/>key: path, size, mtime, version")]
  cache --> host
  host -->|"tinygltf::Model, as today"| store["Retained scene<br/>(importGltf)"]
```

- **One path.** `load {path}` is unchanged. For a model file the host asks the cache first; on a
  miss it starts `fv_import <source> <out.glb>`, waits on the load worker, and reads the result with
  `readModelFile` as today. The prop keeps the source path (scene files, undo's reload, the
  export's name) and its format ("FBX", "VRM").
- **The process.** Started by the renderer with a Windows job object: a memory cap, a time limit,
  and killed with the renderer. Its stdout carries JSON lines: progress for the job's label, the
  notices (what it left out, as D23's), and a final report (meshes, triangles, materials, bones,
  clips, the time per stage). Exit code 0 or a reason.
- **The cache.** `<cacheDir>/imports/<key>.glb` beside the pipeline cache, keyed by the source's
  path, size, modified time and the importer's version. A glTF that checks clean is passed without
  a copy (the report says "use the source"), so big GLBs cost no extra disk. Pruned by age and
  size.
- **Checks.** Accessor and buffer bounds, index ranges, sparse accessors, image references, NaNs in
  positions: the things that crash or corrupt the importer. A file that fails says why.
- **Formats.** glTF and GLB: checked, meshopt unpacked. OBJ: converted, as `TinyConverter` does
  now, moved out. FBX: ufbx to glTF (I1). VRM: a GLB with extensions (I3).

## Phases

### I0: the importer process, today's formats (M *est.*)

- **Work:**
  - `fv_import` target in the renderer's CMake, as `fv_parity` is: no Vulkan, tinygltf, tinyobjloader,
    the meshopt decoder. `readModelFile`'s OBJ and meshopt branches move into it.
  - The host's side: `ImportProcess` (start with a job object, read stdout lines, a deadline, kill),
    the cache lookup and key, and `importModel` calling it before `readModelFile`. The job's label
    follows the progress lines.
  - Limits as settings (`importMemoryMB`, `importSeconds`; I7) applied by `settings.apply`.
  - `fv_import --check` on a GLB: bounds and references; "use the source" when clean.
- **Tests:** `fv_import` on the Khronos samples (`samples/khronos`) and `samples/obj`: the GLB it
  writes imports into the retained scene as the source does (the oracle that compares
  `importGltf` with `nvvkgltf::Scene` stands); truncated and corrupted files exit with a reason;
  the host on a fake importer that crashes, hangs or floods memory fails the load with a notice
  and the scene unchanged; a cache hit starts no process.
- **Measure:** the extra cost of a load through the process (start, the check, the copy for OBJ):
  under 100 ms *est.* for the samples.
- **By eye:** open a GLB, a glTF with textures, an OBJ: as before.
- **Exit:** no model file is parsed in the renderer process; a crashing file leaves the scene.

### I1: FBX through ufbx (L *est.*)

- **Work,** in `fv_import`:
  - Load with ufbx's conversion to right-handed Y-up metres (`target_axes`, `target_unit_meters`),
    geometry modified rather than root transforms added, so node transforms stay clean.
  - Meshes: faces triangulated (`ufbx_triangulate_face`), split by material, vertices deduplicated
    (`ufbx_generate_indices`); positions, normals, the first two UV sets, vertex colours. Tangents
    are the renderer's, as for glTF.
  - Skins: each cluster's bind matrix as the inverse bind; the four strongest weights per vertex,
    normalised (I5). Blend shapes as morph targets with their default weights.
  - Animation: each stack baked to node TRS keys (`ufbx_bake_anim`) as glTF animations; blend
    shape curves as weight channels where the retained clips take them (today node channels only,
    so they wait, with a notice).
  - Materials: ufbx's PBR view when the file has one (Stingray, 3ds Max Physical, Arnold
    Standard), else the classic Phong channels mapped (diffuse, specular to roughness, opacity,
    bump and normal, emission) (I4). Textures by path, resolved against the file's folder and its
    `.fbm` folder; embedded textures written into the GLB.
  - Lights and cameras as `KHR_lights_punctual` and glTF cameras.
- **Tests:** a hand-written ASCII FBX fixture (a skinned cube with a blend shape, two materials, a
  texture and a two-key animation) checked node by node after the import; the Samba sample's
  counts (meshes, joints, the clip's length) and its first and last frame's joint positions against
  ufbx's own evaluation; units and axes on a Z-up centimetre fixture.
- **Measure:** the Samba file's import time and the GLB's size.
- **By eye:** Samba Dancing opens upright at its size, textured, and its dance plays from the
  Animation panel.
- **Exit:** the Samba sample and the fixture open and play; a broken FBX fails with a notice.

### I2: the app (S *est.*)

- `MODEL_EXTENSIONS` gains fbx and vrm; Open's filter, drop and the samples list follow. The
  props' format label shows "FBX" and "VRM". Scene files keep the source path and format, so a
  scene with an FBX opens it through the importer (a cache hit). vitest for the filters.

### I3: VRM (M *est.*)

- **Work:** `.vrm` read as GLB. `VRMC_materials_mtoon` (1.0) and VRM 0.x's MToon lowered to PBR:
  the lit colour as base colour, the shade colour folded into it, emission and the normal map kept,
  outlines and rim left out with a notice. VRM 0.x models face -Z: turned to face +Z at the root.
  The humanoid bone map kept in the GLB's extras for a later posing item; spring bones left out,
  with a notice.
- **Tests:** a VRM 1.0 and a VRM 0.x fixture (built from a Khronos sample with the extensions
  written in): orientation, the MToon lowering, the humanoid map kept.
- **By eye:** a VRM from VRoid Hub opens facing the camera, coloured as its preview.

### I4: USD (XL *est.*, only if signed off)

- A TinyUSDZ prototype in `fv_import` (usda, usdc, usdz): meshes, `UsdPreviewSurface` materials,
  transforms, skeletons. Measured against the Kitchen Set and an Apple usdz before deciding
  between it and OpenUSD (a large build, but the reference). Its own plan if it goes ahead.

## Decisions for the owner

| # | Decision | Recommendation |
| --- | --- | --- |
| I1 | Every model file through the importer (glTF and OBJ too), or only the new formats | **Every file.** The crash safety is the point, and one path is simpler. A clean glTF costs a check, not a copy |
| I2 | What crosses the process boundary: a normalised GLB, or a custom package over shared memory | **A GLB in a cache.** The renderer's model path, export and Material edits stay as they are; the cache makes the second open free. A package pays only if GLB parsing measures slow (I8) |
| I3 | Who starts the importer: the renderer, or the app before it sends the path | **The renderer.** `load {path}`, scene files, undo's reload, the harness and `fv.py` all keep working unchanged |
| I4 | FBX library: ufbx, Assimp, or Autodesk's FBX SDK | **ufbx.** One C file under MIT or public domain, built for FBX (binary and ASCII 6.1 to 7.7) and robust on bad files. Assimp reads more formats with weaker FBX; the FBX SDK's licence forbids shipping it freely |
| I5 | Skin weights per vertex: glTF's four, or eight as the DAZ path's records can carry | **Four now.** `importGltf` reads `WEIGHTS_0` only; most FBX characters use four. Eight later with `JOINTS_1`/`WEIGHTS_1` if a file needs it |
| I6 | After FBX and VRM: USD, Alembic, or neither for now | **VRM, then decide USD on a TinyUSDZ prototype.** Alembic is caches over time and waits for the timeline (item 11) |
| I7 | Default limits for one file | **8 GB of memory and 120 s,** as settings; a hit is a notice naming the limit |
| I8 | fastgltf in place of tinygltf | **Not now.** The renderer would still need a `tinygltf::Model`; decide when a GLB's parse measures slow on a real file |
| I9 | FBX's classic Phong materials: mapped to PBR now, or kept raw until the material model (item 8) | **Mapped now,** as legacy DAZ shaders were (item 5); item 8 can read the raw values from the GLB's extras, which keep them |

## Risks

- **Per-file process start.** A process per model costs tens of milliseconds and a scene of fifty
  models pays it fifty times on a cold cache. Started a few at a time on the load workers, and the
  cache makes the second open free.
- **FBX's variety.** Pivots, geometric transforms, pre-rotations, negative scales, inherit types:
  ufbx resolves them, but a converted file can still differ from the authoring tool. Each
  difference found becomes a fixture.
- **Texture paths.** FBX files often name absolute paths on the author's machine. Resolved by file
  name against the file's folder and its `.fbm` folder, with a notice for what is not found.
- **Disk.** Converted FBX caches next to the pipeline cache; pruned by age and total size.
- **Antivirus.** A new executable started per file can be scanned on each start; measured in I0.

## Where this comes from

- **Read from the code:** `fv_compose.cpp` (`readModelFile`), `tinygltf_converter.*`,
  `fv_host_scene.cpp` (`importModel`), `fv_host_figure.cpp` (the routing by extension),
  `scene_import_gltf.*` (what the retained import takes), `fv_prop_feed.cpp`, the renderer's and
  the figure library's CMake (`fv_parity` as the model for a tool target), `src/lib/actions.ts`
  and `src-tauri/src/native.rs`.
- **From the retained-scene plan:** the hooks table's row for this item, and D23 (content left out
  with a notice).
- **From memory, to check when building:** ufbx's API names and options, TinyUSDZ's coverage,
  VRM's extension names. Every size is an estimate; nothing was built or measured for this plan.
