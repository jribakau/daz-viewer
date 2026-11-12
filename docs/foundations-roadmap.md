# Foundations roadmap (2026-10-27)

The goal is an open-ended, high-quality and performant scene renderer built around DAZ models and
the other popular 3D asset formats. The one change everything else builds on is owning the scene:
today any structural edit turns the whole scene into one glTF and rebuilds every GPU buffer and
ray-tracing structure. Where the renderer fork stops is settled ([fork-boundary.md](fork-boundary.md)).
Three smaller items can start now without waiting for the owned scene: translating older DAZ
content properly, the texture cooker's settings, and presenting frames natively instead of as a
JPEG stream.

An initial draft from reading the code and the backlog. Nothing here was prototyped, and every
difficulty is an estimate. [pipeline-roadmap.md](pipeline-roadmap.md) is the rendering pipeline's
own order of work; open items and what was done are in [improvements.md](improvements.md).

Difficulty: **S** = hours, **M** = a day or two, **L** = multi-day, **XL** = a multi-week rework.

---

## The improvements

Sorted by overall value, except item 7, which the owner put last whatever its value. Numbers stay
as they were, since other documents refer to them. Effect and usefulness are high, medium or low.

| # | Improvement | Immediate effect | Future usefulness | Difficulty | Depends on |
| --- | --- | --- | --- | --- | --- |
| 1 | Native viewport presentation: **done** | High: no JPEG encode or stream latency, no JPEG softness while moving | Medium: HDR output, exact colour | Done | Nothing |
| 2 | Owned retained scene, incremental GPU upload: **done** | High: near-instant wear, add and duplicate; model edits persist | High: the base for items 4, 6, 7, 10, 11, 12 | Done | Nothing |
| 3 | Settle the fork boundary: **decided**, [fork-boundary.md](fork-boundary.md) | Low: nothing visible | High: merge conflicts stop growing | Done | Nothing |
| 4 | Figures on the GPU: **done**, DAZ's skinning and order the only path | High: smoother dials, DAZ-matching bends | Medium-high: animated morphs, live subdivision level | Done | Item 2 helps |
| 5 | Older content: Iray presets when installed, per-shader translation: **done** | High for older libraries | Low-medium | Done | Nothing |
| 6 | Command journal in the renderer process | Medium: undo covers everything, recovery loses nothing | High: scripting and automation | L | Item 2 |
| 8 | Own material model, OpenPBR as a reference: **done** | Medium-high: DAZ materials match by construction | High: every format maps into one model | Done | Nothing |
| 9 | Slang modules with link-time specialization | Medium: optimized shader without a run-time compile | Medium: takes upstream's optimized shader | M to L | Nothing |
| 10 | Texture residency under a VRAM budget: **fits at load, streaming by view left** | Medium: large scenes fit | Medium-high | L for what's left | Nothing |
| 10a | Cooker tweaks: compression on disk **done**; a better colour preset rejected | Low-medium: a cache about 2.6 times smaller | Low | Done | Nothing |
| 11 | Timeline: time-sampled props, dForce cache, motion blur | Low-medium | High for animation | L | Items 2 and 4 |
| 12 | Geometry at scale: partitioned and cluster acceleration structures | Low for figure scenes | Medium for large environments | L, NVIDIA-only | Item 2 |
| 13 | Typed protocol from one schema | Low | Low-medium | M | Nothing |
| 7 | Importer layer in its own process: **bottom of the backlog** (2026-10-30) | Medium: FBX opens a large asset pool; bad files can't crash it | High | L, then M per format, XL for USD | Item 2 |

## Order of work

```mermaid
flowchart LR
  subgraph now["Start now"]
    i3["3 · Fork boundary<br/>decided"]
    i5["5 · Older content<br/>S to M · independent"]
    i10a["10a · Cooker tweaks<br/>S · independent"]
    i1["1 · Native viewport<br/>L · independent"]
  end
  subgraph foundation["Foundation"]
    i2["2 · Owned scene<br/>XL · needs 3"]
    i4["4 · Figures on GPU<br/>L · 2 helps"]
    i9["9 · Slang modules<br/>M to L · independent"]
  end
  subgraph onscene["On the new scene"]
    i6["6 · Command journal<br/>L · needs 2"]
    i10["10 · VRAM budget<br/>L · needs 2"]
    i13["13 · Typed protocol<br/>M · independent"]
  end
  subgraph long["Long programmes"]
    i8["8 · Material model<br/>XL · needs 3 and 9"]
    i11["11 · Timeline<br/>L · needs 2 and 4"]
    i12["12 · Large scenes<br/>L · needs 2"]
  end
  subgraph last["Bottom of the backlog"]
    i7["7 · Importers<br/>L · needs 2"]
  end
  now --> foundation --> onscene --> long --> last
```

The first phase needs nothing else and gives the most visible gains. The owned scene in phase two
unlocks almost everything after it. The material model waits on the fork decision and on Slang
modules, so generated shaders don't mean compiling from source at run time.

## Each item in brief

1. **Native viewport presentation.** *Done 2026-10-27:* the renderer presents into a DirectComposition
   layer under the transparent webview, through a D3D11 swapchain on a surface the app hands it
   (`frame_present*`, `src-tauri/src/viewport.rs`); the MJPEG stream stays as the fallback and for the
   harnesses ([native/README.md](../native/README.md)). It removes the JPEG softness, not the softness of
   RTX moving frames, which is DLSS Ray Reconstruction from one sample per pixel. HDR output is still
   to do: an FP16 swapchain and a display transform from the renderer's linear image.
2. **Owned retained scene.** A scene of entities over an asset store, uploaded to the GPU piece by
   piece; glTF becomes an import and export format. *Planned 2026-10-27:*
   [retained-scene-plan.md](retained-scene-plan.md). Since P4 the host feeds the retained scene and
   glTF is import and export only; since P5 a structural edit feeds deltas, with no device wait.
   *Done 2026-10-28* through P7: a hair wear's render thread about 77 ms (was about 310), static
   BLASes compacted, a duplicated model sharing its source's meshes. The by-eye checks are open.
3. **Fork boundary.** *Decided 2026-10-27* ([fork-boundary.md](fork-boundary.md)): nvpro_core2 stays
   tracked and merged; vk_gltf_renderer is ours, its upstream reviewed and ported by hand area by
   area. The 10f2de0 review ([upstream-10f2de0.md](upstream-10f2de0.md)) showed the merge cost.
4. **Figures on the GPU.** Morph deltas resident on the GPU, so a dial sends only its weights;
   subdivision of the posed mesh from precomputed tables; real TriAx skinning. Today morphs and
   subdivision run on the CPU in the figure library, and TriAx keeps only each vertex's strongest
   axis weight (`figure/dson/rig.cpp`). *Planned 2026-10-28:* [gpu-figures-plan.md](gpu-figures-plan.md):
   the morph sum stays on the CPU on the cage; subdivision, normals, tangents and DAZ's skinning
   (dual quaternion blended with linear, which Genesis 9 asks for) move to the GPU. *Done
   2026-10-28* through F5: the path is the default (raster dial drag about 41 → 57 frames/s, a
   figure load 569 → 431 ms); DAZ's skinning and its order (pose the cage, then subdivide) are the
   only path since 2026-11-01 ([scene-memory-plan.md](scene-memory-plan.md) step 3). Left for when
   asked or measured (F6): a live subdivision level, resident morph deltas, HD morphs (built 2026-11-12), TriAx.
5. **Older content.** *Done 2026-10-27:* DAZ's Default shader, UberSurface and Age of Armour's
   Subsurface shader are translated parameter by parameter (`figure/dson/legacy_materials`), and a
   3Delight item worn from the Library takes its installed Iray preset when one keeps its look
   (`chooseIrayPreset`). About 200 of the library's loadables are legacy and 17 have an Iray preset,
   so the translation carries most of it. Its glossiness curve is uncalibrated against DAZ Studio.
6. **Command journal.** Every edit as a typed operation in the renderer process; undo, recovery and
   scene files built on that record; scripting on the same commands. Undo lived in the app
   (`src/lib/undo`) and worked out inverses from the topics; since C4 the renderer keeps it. *Planned 2026-10-28:*
   [command-journal-plan.md](command-journal-plan.md): ops with inverses captured in the renderer,
   history as two commands and a topic, the journal on disk for recovery; decisions J1–J8 signed off.
   *Done 2026-10-28* (C0–C6): the renderer's history, gestures and groups, the scene kept for a crash
   (a snapshot of records, not an op journal), and `scripts/fv.py`, a Python client the pipeline
   harness runs on.
7. **Importer layer.** One importer per format into the asset store, in its own process: ufbx for
   FBX, fastgltf, VRM, later USD and Alembic. Today glTF, GLB and OBJ load through tinygltf in the
   renderer. *Planned 2026-10-28:* [importer-plan.md](importer-plan.md): `fv_import`, a process the
   renderer starts per file, writes a checked GLB into a cache; FBX through ufbx first, then VRM;
   USD on a prototype; decisions I1–I9 for the owner. *Moved to the bottom of the backlog
   2026-10-30:* not started; the plan stands for when it is picked up.
8. **Own material model.** OpenPBR as the surface every format lowers into; DAZ's Iray shaders
   compiled by the MDL SDK where the user has them installed. Today DAZ surfaces lower to glTF plus
   custom extensions (`figure/materials/lower.cpp`). *Planned 2026-10-28:*
   [material-model-plan.md](material-model-plan.md): DAZ's channels read as its MDL defines them
   first (M0). An OpenPBR closure was tried behind a switch and dropped at 10x the trace (2026-10-30): the
   plan is now our own small material over our own closure, with OpenPBR as a reference. The MDL SDK route
   is recommended against (Uber's mapping is inside DAZ Studio's plugin), and one evaluator with
   feature gates drops item 9 as a prerequisite; decisions M1–M14 signed off 2026-10-30. Phases M0 and
   M1 done (a CPU copy of the closure, a sweep of the library's 19,833 surfaces, a linear capture).
   Since then: coat darkening and energy compensation in our closure (+3.2% on the trace);
   `fv::mat::Material` in place of glTF in the retained scene, with every row of the library unchanged;
   a real second specular lobe and a coloured coat, which tints its reflection as DAZ's MDL says (+3.0%).
9. **Slang modules.** Precompiled shader modules specialized at link time, instead of macro variants
   compiled from source. *Investigated 2026-10-27* ([slang-modules.md](slang-modules.md)): linking
   modules is still a run-time Slang compile, and the app never runs the optimized shader today.
10. **Texture residency.** Mips streamed on demand under a VRAM budget. **10a:** *Done 2026-10-28:*
    cooked files are zstd-compressed on disk (38% of their size; `src-tauri/src/texcache.rs`). A better
    BC7 preset for colour maps was measured and rejected: 51.6 dB already, 1.8 dB more at ten times the
    cook. **10b:** *Done 2026-10-30:* Max texture size works again (the renderer took the whole cooked
    file whatever it said), and textures are lowered to fit GPU memory as they arrive, resident ones too,
    with a notice; one that still finds no memory keeps the default image instead of ending the process.
    **Left, not started:** detail by what the view needs. A dressed figure at 2.67 GB is 1.61 GB of
    textures, and about 4 to 5 fit a 4080 at 4K, so one level down all round gets about 8: worth doing
    when a real scene runs out. It needs loading off the render thread and a rule for a still whose
    textures arrive late, and the path tracer samples mip 0 today, so normal maps, roughness and
    cutouts would have to stay sharper than the view asks.
11. **Timeline.** Every prop evaluated at a time: clips, Alembic caches, keyed poses, cameras and
    lights; a dForce cache; motion blur. Today one clip plays at a time across the scene.
12. **Geometry at scale.** Partitioned acceleration structures and cluster geometry for large
    instanced environments.
13. **Typed protocol.** One schema generating the C++ and TypeScript sides; today both are written
    by hand to the lists in `fv_host.hpp` and `fv_view.hpp`.

Poser-format Generation 4 figures, such as Victoria 4, are not covered by any item: they need an
importer and joint model of their own.

## Decisions to make before starting

- Windows only, or Linux too: native presentation and the build both depend on it.
- Whether the packaged app may ship Slang and shader sources, or must keep every shader prebuilt.
- OpenPBR as the material model, and whether MDL is in scope given DAZ's shaders come from the
  user's install.
- Which formats first after FBX: VRM, USD or Alembic.
- Whether Poser-format Generation 4 figures are in scope at all.

## Where the numbers come from

- **Measured, from [improvements.md](improvements.md):** before the retained scene, a wear's rebuild
  took 1.35 s, 1.1 s of it building the figure's glTF (the hair's strand directions, since measured on
  the wear's worker); a wear now feeds deltas with no rebuild, not measured yet
  ([retained-scene-plan.md](retained-scene-plan.md), P5); stream latency at the socket was 41 ms in Real-time and 56 to 69 ms
  in RTX, before the browser decodes and shows the frame.
- **Read from the code:** the current behaviour named under each item, by file and symbol.
- **Estimated:** every difficulty and every effect not listed above. None of it was built, timed
  or rendered.
