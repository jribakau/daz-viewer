# Agent notes: Figure Viewer

The renderer fork has its own guide: [native/vk_gltf_renderer/CLAUDE.md](native/vk_gltf_renderer/CLAUDE.md).

## Testing is by request, not by default

The user checks changes by eye in the app. Running tests used to take up to 90% of a small change's
time, so the default is to make the change and hand it over.

- **Default:** make the change and build what it touches. A renderer C++ or shader change ships
  only once the exe is relinked (`pnpm renderer:build`). Then hand it over and say exactly what to
  look at, and where.
- **Not by default:**
  - the full unit suite, render tests or vitest runs;
  - the pipeline harness (`scripts/pipeline-baseline.py`), benchmarks, or A/B builds;
  - review workflows;
  - writing new tests.
- **Test without asking** only when the user can't check it by eye, or would struggle to:
  - timing and performance;
  - numbers (energy, parity, a solver's error);
  - something that shows only in rare frames, or on assets they don't have;
  - a change whose effect you can't otherwise tell.

  Run the narrowest check: the one test or script for the code you touched.
- **Ask first** when a check would take more than a few minutes. Ask in one line: what it would
  show and roughly how long it takes. Carry on with the change meanwhile, or offer it at handover.
- When the user says otherwise ("test it", "run the harness", "A/B it"), do that.
