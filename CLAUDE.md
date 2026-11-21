# Agent notes: Figure Viewer

The renderer fork has its own guide: [native/vk_gltf_renderer/CLAUDE.md](native/vk_gltf_renderer/CLAUDE.md).

## The native app (branch fv-native)

A Qt 6 app (`app/`) with the engine in-process (`engine/`), replacing the Tauri app and the renderer
process piece by piece; both of those keep building as before until then. The engine draws on a render
thread of its own and the UI only posts commands to it (`fv::render::Viewport`), so nothing the
engine does can freeze the window. Build with `pnpm app:build` (the root `CMakeLists.txt`, Qt from
`FV_QT_DIR`), test with `pnpm app:test`; `build/bin/Release/figure_viewer.exe --validation --smoke 4000`
opens it for four seconds and exits 1 if anything logged an error (`--scene file.glb` opens a glTF
too). A smoke run opens behind the user's windows without taking the focus and shows no dialogs;
still, run the app only when a change needs it, not as a loop of experiments on their screen. Shaders are Slang, compiled at build time (`engine/CMakeLists.txt`, `FV_SHADERS`).
The document lives on the UI thread in `fv::session::Session`, which owns the camera's controls and
opens files on a loader thread of its own; the viewport only draws what it is sent (a copy of the
stage, a scene to build) and is never read back. A scene's GPU build runs on the viewport's build
thread, on a second queue (`SceneBuilder`), so anything that waits for the whole device
(`Device::waitIdle`, a swapchain rebuild) must hold `Device::queueLock()`; the render thread waits on
its own queue otherwise. The renderer path traces a still into an accumulation; while the view
changes, DLSS Ray Reconstruction draws it instead (`render/ray_reconstruction.*`, the shader's
`path_trace_dlss.slang` variant), and a second network of it denoises the still as it refines
(`render/still_denoiser.*`, `path_trace_still.slang`). How it draws is the user's `render::RenderSettings`,
which the sidebar's Render tab (`app/sidebar.*`, `app/render_panel.*`) keeps between runs; its Light and Camera tabs (`app/stage_panels.*`) edit the document's stage through the session; an HDR environment (`Environment::Source::Image`) is read on the session's loader, its sampling made on the viewport's build thread and its upload on the render thread, and the document takes it once it is drawn; a `--smoke` run draws with the defaults. Materials' images are decoded at import
(`io/image_decode.*`: KTX2 through nvimageformats, PNG and JPEG through stb_image) and read by the
path tracer from a bindless set (`render/scene_textures.*`), their level of detail by ray cones. Its SDK is the old renderer's build's copy
when that exists, otherwise nvpro_core2's FindNGX downloads it (1.4 GB unpacked). A scene file's DAZ figures are read
by `engine/daz` (a port of the old `fv_figure`, reworked) from the content library, `assets/daz` above the exe or the settings'
`daz/libraries`: their geometry skinned to their skeleton (the model's nodes, what they wear following its bones) and posed as
the scene has them (`Prop::pose`, skinned by `scene::flatten`, linear and dual quaternion), shaped by the dials of the
Morphs folder beside the figure's .dsf (`daz/morph.*`: every file skimmed once a store, its formulas evaluated with the
bones' channels in `daz/formula.*`: a character's shape, its joints, an expression, the joint correctives), what they wear
fitted to that shape as DAZ Studio's auto-follow fits it (`daz/follow.*`: each vertex bound to the closest point of the body
at rest, of its own limb, and moved as that point is, but by an item's own copy of a dial where it has one; a rigidity
group as one block), then the material presets a character's script and the scene put on, lowered to the renderer's
materials; tests that read the real library run only when `FV_DAZ_LIBRARY` names it.

## Conventions for `engine/` and `app/`

The renderer fork and nvpro_core2 keep nvpro's own style (`native/.clang-format`) until the fork is
retired.

- C++23. `.clang-format` (nvpro_core2's, with opening braces attached to their line) is the style,
  with clang-format 22 (Visual Studio 18 ships it). A Claude Code hook (`.claude/settings.json`)
  formats each C++ file in `engine/` and `app/` after every edit; `python scripts/clang_format.py
  --fix` formats the lot, and `--check` lists what isn't formatted.
- Every target of ours goes through `fv_module`, `fv_test` or `fv_target_defaults`
  (`cmake/FvTargets.cmake`); include our headers from the repository root
  (`#include "engine/core/worker.hpp"`). Warnings are errors.
- Tests sit beside their module (`engine/<module>/tests/`), one exe per module (`fv_<module>_tests`).
- **No magic numbers.** Every tunable value, limit or default is a named `constexpr` constant
  (`kMaxNodeDepth`, `kAcquireTimeout`), defined once beside the code it governs, with a comment
  saying what it is, its unit, why it has that value, and what happens past it. Facts of a format
  (a bit layout, a spec's value) are named too where they're used more than once; test data may
  stay inline.
- **Doc comments on declarations,** so the editor shows them on hover: `///` above a declaration in
  a header (`///<` after a member), its first line a one-line summary; `@param` and `@return` where
  a function's arguments aren't obvious. A class's description sits on the class, not at the top of
  the file. Plain `//` is for notes inside function bodies. Keep them short: they are tooltips.
- Slang shaders, not GLSL. **Initialise a struct you declare in Slang** (`Foo f = {};`): a bare
  `Foo f;` gets none of its member defaults.
- Text files are stored as LF (`.gitattributes`). Never commit CRLF.
- **Strings are UTF-8,** paths included. Every executable runs with UTF-8 as its code page
  (`cmake/utf8.manifest`, through `fv_target_defaults`), so `argv`, the environment and a narrow
  `std::filesystem::path` are UTF-8 too. Give the Win32 `W` functions UTF-16 (a path's `c_str()`);
  from Qt, hand the engine `QString::toStdWString()` and take its strings with `fromStdString`.
- Reuse before you write: nvpro_core2's helpers and the engine's own first.

## Unit tests yes, manual QA by request

The user checks the result by eye in the app. Agent-run QA used to take up to 90% of a small
change's time, so it is not a default step.

- **Do:** write and run unit tests (the renderer's gtest suite with `pnpm renderer:test`, vitest)
  for the code you change.
  Build what it touches: a renderer C++ or shader change ships only once the exe is relinked
  (`pnpm renderer:build`). Hand over saying exactly what to look at, and where.
- **Not by default:** manual QA, meaning anything that checks the result by rendering or driving
  it:
  - headless renders and render tests (`tests/render/*.py`);
  - the pipeline harness (`scripts/pipeline-baseline.py`), benchmarks, or A/B builds;
  - screenshots or crop sheets;
  - review workflows.
- **QA without asking** only when the user can't check it by eye, or would struggle to: timing and
  performance, numbers (energy, parity, a solver's error), something that shows only in rare frames
  or on assets they don't have. Use the narrowest check.
- **Ask first** when a check would take more than a few minutes. Ask in one line: what it would
  show and roughly how long it takes. Carry on meanwhile, or offer it at handover.
- When the user says otherwise ("render it", "run the harness", "A/B it"), do that.

## Removed docs

The plans, audits, idea lists and the backlog (`docs/improvements.md`) were removed on 2026-11-20.
A comment that still names one points into history: `git log --diff-filter=D --oneline -- docs/<name>.md`
finds the commit, and `git show <commit>^:docs/<name>.md` prints the file.
