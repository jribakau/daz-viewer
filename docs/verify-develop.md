# Verifying `develop` on real hardware

Instructions for an agent (or a person) checking the `develop` branch on the target machine:
Windows 11, an NVIDIA RTX GPU, the WebView2 runtime, and a real DAZ content library.

`develop` is about 50 commits ahead of `master`. Its unit tests pass, and the frontend was exercised in
Chromium on a software GPU (SwiftShader). Nothing below has run on Windows, in WebView2, on a real
GPU or in the packaged app, and the Rust crate was type-checked for Windows (`cargo clippy`) but
never linked or launched. These checks cover that gap.

## Rules

- **Report, don't fix.** Record every check as PASS, FAIL or SKIP (with the reason). A failure needs
  steps to reproduce, what you expected, what happened, and evidence: console lines, numbers,
  screenshots. Change code only if the user asks; then use one commit per fix, on `develop`.
- **Don't push or rewrite history** on any branch, here or in the submodules.
- Write results to `verify-results.md` at the repo root (not committed), in the format at the end.
- Rust's `eprintln!` output (texture cooker messages) shows in the terminal that runs
  `pnpm tauri dev`. The frontend's console is in the WebView2 DevTools: right-click › Inspect in
  a dev build.
- If a check needs content the machine doesn't have (a 16K texture, a DIM package), mark it SKIP.

## A. Build and automated checks

| # | Step | Expected |
|---|---|---|
| A1 | `git checkout develop`, then `git submodule update --init --recursive` | `git -C native/vk_gltf_renderer rev-parse --short HEAD` prints `ad8c756`. `pnpm rtx:build` does **not** move a submodule that is already checked out, so this step is required on a machine that built `master` (`a5b9de6`). The commit is on the fork's `develop` branch; its `figure-viewer` branch is still at `a5b9de6`. |
| A2 | `pnpm install` | The three-gpu-pathtracer patch is applied: `node_modules/three-gpu-pathtracer/src/webgpu/WebGPUPathTracer.js` contains `if ( hash === this.hash ) return false`. |
| A3 | `pnpm check` | 0 errors, 0 warnings. |
| A4 | `pnpm test` | All test files pass (one is skipped by design: it needs an OpenSubdiv build). |
| A5 | `cd src-tauri`, then `cargo clippy --all-targets` and `cargo test` | No warnings. All tests pass: the texture cooker, installer (it uses Windows' `tar.exe`), library scan, protocol and MCP event parsing. This is the first full build of the Rust side on Windows. |
| A6 | `pnpm rtx:build` | Builds `native/vk_gltf_renderer/_bin/Release/vk_gltf_renderer.exe`. |
| A7 | `pnpm tauri dev` | The app opens. The console shows `[viewer] WebGPU on <your GPU>`, not `WebGL2 fallback`. |

## B. Texture cache

The cooker is `src-tauri/src/texcache.rs`; the cache sits in `assets/.cache/textures` when run
from source. `COOKER_VERSION` went from 2 to 4, so every texture is cooked again on first use. Normal maps now cook at BC7's best preset, about ten times slower than other maps (once; then cached).

| # | Step | Expected |
|---|---|---|
| B1 | Render › Textures › clear the cache. Load a Genesis figure with clothing and hair, then load it again. | The first load is slower (cooking). The second is fast, with no `[texcache]` warnings in the console. Record both `[load]` console lines. |
| B2 | Find a texture whose sides aren't multiples of 32 (2000, 3000 px are common) and look at it close up. | As sharp as on `master` or sharper, with no darkening. |
| B3 | Zoom out until hair and lashes are small on screen. | No dark or coloured fringes around strands (mips are now averaged by alpha). Compare with `master` if a build is at hand. |
| B4 | If any source texture is 16K, load the item that uses it. | It loads from the cache (no `loading the source image` warning in the console). |
| B5 | Close the app. Cut one cooked `.ktx2` in the cache folder to its first 1000 bytes (PowerShell: `$b = [IO.File]::ReadAllBytes($f); [IO.File]::WriteAllBytes($f, $b[0..999])`). Relaunch and load the item using it. | The terminal shows `[texcache] … cooking it again`. The texture shows correctly, and the other textures keep loading. Repeat with the RTX renderer running (I1): it gets a valid texture too. |
| B6 | Close up on skin pores, fabric weave and other fine normal-map detail, in Real-time and in RTX. | No blocky sparkle or faceting in the shading; compare with `master` if a build is at hand. |

## C. DAZ figure loading

| # | Step | Expected |
|---|---|---|
| C1 | Load Genesis 8 and Genesis 9 figures, each dressed with clothing and hair. | Nothing missing. Materials look right: skin, PBRSkin detail and makeup, eyes, hair. |
| C2 | Subdivision setting at levels 0, 1 and 2. | The shape matches DAZ Studio at the same level. No cracks at UV seams. Morphs and posing still work at each level. |
| C3 | Apply body shapes that move joints (height and proportion morphs), then bend elbows, knees and shoulders. | Joints bend in the right place for the shape, and joint correctives fire (no collapsing at shoulders or knees beyond what DAZ Studio shows with linear skinning). |
| C4 | Use controller dials that drive several morphs. | The driven morphs move with the dial. |
| C5 | On a figure with a geograft, show and hide it in the Wardrobe, at SubD 2 as well. | No holes or overlaps. A toggle takes well under a second. |
| C6 | Dress the figure, then apply body morphs. | Worn items follow the body shape. |
| C7 | Note the `[load]` console line for a large character. | Record it. If a `master` build is at hand, the same load there for comparison. |
| C8 | If a scene in the library uses DAZ Studio instances (Create › New Node Instance, or a scatter tool such as UltraScatter), load it. Or make one in DAZ Studio: a prop, a node instance of it, and an instance group, saved as a scene. | A warning names the instance nodes, which aren't drawn yet; the rest of the scene loads. Keep the `.duf` (and say where its instances should be): it's the sample the instance support needs. |

## D. Viewport (real-time)

| # | Step | Expected |
|---|---|---|
| D1 | View › Stats overlay on. Orbit continuously. | It reads `fps · GPU x ms · CPU y ms`. When not GPU-bound, GPU ms is well under the frame interval (16.7 ms at 60 fps), and the GPU figure updates as the load changes. |
| D2 | Move the sun (Lighting panel). Play an animation. Lower the sun near the horizon. | The shadow follows the sun and the animation. Orbiting alone doesn't redraw it. At a low sun, shadows still reach the floor's edge. |
| D3 | Turn AO off, orbit, then stop. Repeat with AO on. | TRAA converges after stopping. No ghosting trails on the figure in either setting. |
| D4 | Pose the figure with arms raised. Click the hands, face and clothing. Then hide a group in the scene tree and click where it was. | Each click selects the mesh under the cursor. A hidden group isn't picked. |
| D5 | Drag a morph slider, and pose with the gizmo. | Stays fluid; no hitches while dragging. |
| D6 | View › Smooth motion on. Flick-orbit in Real-time, then in Path trace (a lower frame rate). Try a high-polling mouse too if one is at hand. | The glide after release lasts about as long in both modes (about half a second), and dragging follows the mouse the same way. |

## E. Web path tracer

| # | Step | Expected |
|---|---|---|
| E1 | Switch to Path trace. Change the pose, so it captures again. Record with the DevTools Performance panel. | No long main-thread task during the capture (tangents are now made in workers). Normal maps look the same as on `master`. |
| E2 | With a static prop that has a normal map in the scene: path trace once, then back to Real-time. | The prop's real-time shading is the same before and after the capture. |
| E3 | Load a large HDR or EXR environment (8K if available). | The UI stays responsive while it loads (the spinner animates). The environment and its rotation look as on `master`. |

## F. Images without the cache

| # | Step | Expected |
|---|---|---|
| F1 | Render › Textures › turn the cache off. Load an item with TIFF maps (many DAZ normal and bump maps are TIFF). | It loads with its TIFF textures, and the UI stays responsive (TIFFs decode in workers). Turn the cache back on afterwards. |

## G. Library window and scan

| # | Step | Expected |
|---|---|---|
| G1 | Set or re-select the DAZ library folder, so it scans. | Note the time from start to list. Items and thumbnails are present, including thumbnails whose file-name case differs from the `.duf`. If possible, compare item counts with `master`. |
| G2 | Open the largest category and scroll to the end. Search, then clear the search. Close and reopen the window. | No 600-item cap. Names are clamped to two lines, with the full name in the tooltip. A new search starts at the top. Reopening is instant. |
| G3 | If the library is on a network drive or under an unusual path, browse and load from it. | Works as on `master`. |

## H. Installer

| # | Step | Expected |
|---|---|---|
| H1 | Install a DAZ Install Manager archive (`IM000…zip`) and a plain library-folder zip. Then uninstall one. | Both are listed with sensible names; their files land in the library. Uninstall removes them. |
| H2 | Install a package whose base product isn't installed. | The missing-dependency notice appears, as on `master`. |

## I. RTX renderer

| # | Step | Expected |
|---|---|---|
| I1 | Choose RTX in the toolbar. | The renderer starts and streams frames. |
| I2 | Drag morph sliders and pose while RTX runs. | Edits arrive live and smoothly. No `set_vertices` errors in the console. |
| I3 | Render › Skin: switch between the default and volumetric modes. | Both render skin. Volumetric shows no dark blotches around the eye sockets or mouth. |
| I4 | Close up on PBRSkin skin with a detail map, and on makeup. | Detail normals and makeup are visible, as in the real-time view. |
| I5 | Look at hair edges. | Soft, alpha-hashed strand edges, not hard cutouts. |

## Commits by area (for bisecting a failure)

| Area | Commits |
|---|---|
| Texture cooker and cache | `2695cbd`, `4a3887a` (decode limit), `34630ec`, `b4ad6b2` |
| Texture streaming | `3c6d6bb` |
| DAZ loading and workers | `7ca8891`, `5b2e809`, `dc80d22`, `b811a93` |
| Subdivision | `2f37887`, `82bce56` |
| Formulas, posing, morphs | `b4f7e5e`, `6d9a547`, `67dc4d7`, `a9d31f9` (normals) |
| Materials | `b79de97`, `b1f65b0`, `1377491`, `12f5afd` |
| Viewport, lighting, shadows | `ce02d02`, `66ec85a`, `a12a7e5`, `bd91bf0` (stats overlay), `3d0cac5` (camera damping) |
| Picking | `731d164` |
| Web path tracer | `22415ee`, `128be6b`, `27f56a6` |
| Image decodes in workers | `0d562c1` |
| Library, installer, protocol | `5044112`, `0d32779`, `0c76e36`, `be02c6b`, `4a3887a`, `413c364` (morph listing) |
| RTX | `862cdaf`, `0ed3894`, `b0ef29c`, `808e6f3`, `e6089af`, `58c0603`, `37d3908`, `4fefb8e` |
| UI | `a808bf4`, `eba36c0`, `2cd6674` |

## Results format

```
# develop verification — <date>, <GPU>, <driver>, WebView2 <version>

| # | Result | Notes |
|---|---|---|
| A1 | PASS | ad8c756 |
| B1 | PASS | first load 41.2 s, second 6.8 s ([load] lines below) |
| D1 | FAIL | GPU ms stuck at 0.0 while orbiting; screenshot shots/d1.png |
...

## Failures
### D1 — <title>
Steps: …
Expected: …
Actual: …
Evidence: …
Suspect commits: …

## Numbers
- [load] lines, first and second load
- Library scan time
- Stats overlay readings
```
