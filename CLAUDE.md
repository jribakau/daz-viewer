# Agent notes: Figure Viewer

The renderer fork has its own guide: [native/vk_gltf_renderer/CLAUDE.md](native/vk_gltf_renderer/CLAUDE.md).

## The native app (branch fv-native)

A Qt 6 app (`app/`) with the engine in-process (`engine/`), replacing the Tauri app and the renderer
process piece by piece; both of those keep building as before until then. The engine draws on a render
thread of its own and the UI only posts commands to it (`fv::render::Viewport`), so nothing the
engine does can freeze the window. Build with `pnpm app:build` (the root `CMakeLists.txt`, Qt from
`FV_QT_DIR`), test with `pnpm app:test`; `build/bin/Release/figure_viewer.exe --validation --smoke 4000`
opens it for four seconds and exits 1 if anything logged an error (`--scene file.glb` opens a glTF
too). Shaders are Slang, compiled at build time (`engine/CMakeLists.txt`, `FV_SHADERS`).
A file loads on the viewport's loader thread, and its GPU build goes to a second queue from there
(`SceneBuilder`), so anything that waits for the whole device (`vkDeviceWaitIdle`, a swapchain
rebuild) must hold `Device::queueLock()`; the render thread waits on its own queue otherwise.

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
