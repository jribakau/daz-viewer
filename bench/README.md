# Load benchmark

Measures how long a DAZ figure and a worn item take to appear and to finish texturing, with the
app's own viewer and loaders, and compares git refs side by side. It needs no DAZ content, no
Tauri and no GPU, so it runs on a laptop, a CI runner or a cloud container.

```sh
pnpm bench                              # the working tree, warm and cold texture cache
pnpm bench --ref origin/master          # A/B: the working tree against master
pnpm bench --scenario cold --repeat 5   # one scenario, more runs
pnpm bench --ref origin/master --mip-view   # images show which mip level each surface samples
pnpm bench --sliders                    # also morph and pose slider drags
pnpm bench --idle                       # also how often an untouched viewer runs its frame loop and draws
pnpm bench --rtx [path/to/vk_gltf_renderer] # also the RTX renderer
```

Each run prints a table of medians and writes `bench/.out/report.md`, `results.json` (every run,
with the loader's stage timings) and the final image of each tree and scenario.

## What it runs

- **Content:** `test/fixtures/make-heavy-figure.mjs` writes a Genesis-sized library: a figure of
  about 24,000 vertices with eight surfaces, 41 morphs its character preset applies, and a
  conforming shirt; 46 texture maps in all.
- **Texture cache:** `texserve-mock.mjs` stands in for the Rust texture server with the same URL
  contract. It serves real BC7 KTX2 chains (4K maps, trimmed to the size asked for), and models
  what makes the real one slow: a pool of workers that each block for a whole cook, a few cook
  slots, a cook time per map (longer for normal maps) on a cache miss, and the loopback bandwidth.
- **Viewer:** `page/bench.ts` builds the real `Viewer` and calls the real `loadModel` and
  `Wardrobe.wear` in headless Chromium, WebGPU on SwiftShader. The runner copies the page into
  each tree under test (a git worktree for `--ref`), so the imports resolve to that tree's code.

Scenarios: `warm` (every map already cooked), `cold` (a first load: each map is cooked on first
request) and `nocache` (the cache off: the library's source images).

## Sliders

`--sliders` drags a whole-body morph (the shirt follows it), a local morph and a head bend the
way the panels do: 60 input events 8 ms apart (a 125 Hz mouse), each calling `morphs.set` or
`rig.set` as the panel's handler does. For each drag the report gives what one input blocks the
page for (median and 95th percentile), the gaps between animation frames meanwhile (jank), and how
much later than its last input the drag finishes drawing. Input times are CPU work and compare
across machines roughly as CPUs do; frame gaps include the software GPU, so compare those between
trees only.

## RTX

`--rtx` adds the native renderer, driven like the app drives it (`src-tauri/src/rtx.rs`): headless,
over MCP, given what the app's own `exportScene` writes in the page. Once per tree, on the first run
of the first scenario:

- the page exports the figure (what RTX starts with), the figure with the shirt, and, where the
  tree can, the shirt alone, each timed; the texture server writes real BC7 files for the maps
  the exports name by path;
- the renderer starts on the figure, then the shirt goes on both ways the app has done it: the
  whole scene reloaded (`scenefile`), and the shirt merged in (`vk_gltf_add_scene`); both images
  are compared, and must match;
- then taking the shirt off (hiding it), and the latency of live edits: a bone, a band of 2,000
  vertices, every vertex.

The renderer needs a GPU with ray tracing, or Mesa's lavapipe (`mesa-vulkan-drivers`) with a
renderer built with `-DUSE_SOFTWARE_VULKAN=ON`, which leaves out the barycentrics only its raster
view needs. On lavapipe a frame takes about a second, and an MCP call waits for the frame in
flight: the renderer's times are good for comparing the two ways, not as figures.

Each tree's renderer gets its own `--cacheDir` inside the tree's output folder, which the run
deletes first, so no tree reuses another's compiled SPIR-V or `pipeline_cache.bin`. The GPU
driver keeps a shader cache of its own that every tree shares: with `--ref`, a later tree with
the same path-tracer shader can build its pipelines faster than the first, so compare
`renderer: start` across trees with that in mind.

## The gate

A run can be judged instead of just read. `--save` snapshots a tree's medians and final images;
`--check` runs again and compares, exiting non-zero when anything got worse.

```sh
pnpm bench --save bench/.baseline                # snapshot the working tree (do this on master)
pnpm bench --check bench/.baseline               # judge the working tree against it
pnpm bench --ref origin/master --check           # no snapshot: judge against master in one run
pnpm bench --check bench/.baseline --margin 1.5  # a noisier machine: widen every time margin
```

Each number is judged by what it is (`bench/gate.mjs`, `ruleFor`):

- **Times** (load, first frame, slider latency) fail only when worse by a relative margin *and* an
  absolute floor, so a 0.2 ms metric cannot fail on jitter and a 3 s one cannot slip by 10%.
- **Bytes, texture memory and request counts** do not depend on the machine: a 2% margin.
- **Page errors** must be zero.
- **Images** are compared pixel by pixel. The software rasterizer is deterministic, so a picture
  that moved moved because the change altered what is drawn. With `--rtx`, putting the shirt on by
  merge and by reload must also give the same picture.

The verdict is printed and written to `bench/.out/gate.md`. A baseline from a different GPU
adapter is warned about: times are only comparable on the same machine. Keep baselines local
(`bench/.baseline` is ignored); an intended visual change is accepted by saving a new one.

## What the numbers mean

| Row | Measured as |
|---|---|
| loadModel returned | start of the load to `loadModel` resolving |
| first frame | to two animation frames after `setModel`, as the app's load timer marks it: shader compilation and the first draw included |
| textures in | to the last asset request, once none has run for 1.5 s (with streaming, after raising) |
| texture MB | GPU memory the texture streamer holds |
| MB served, requests | what the texture server sent |
| close-up: textures in | after the load, the camera moves most of the way in (detail the textures don't start with); time until the streamer has fetched what it needs |
| final / close-up image vs first tree | mean and largest per-channel difference (0–255) of the scene drawn into a render target, before and after the close-up |
| (results.json) `streamed`, `textures` | per texture: the streamer's resident and wanted size; what three and the GPU hold (mip levels, format, filters) |

**Accuracy.** The mock tints each mip level with a colour of its own, so the final image shows
which resolution every surface samples: two trees that end with the same detail give the same
image, and a difference marks where one samples finer levels than the other has. With
`--mip-view` the images show each surface's base colour map unlit, in pure level colours (red the
full size, then orange, yellow, green, cyan, blue, purple), so a pixel's colour is the level the
GPU sampled there. A surface in a single solid colour samples one level everywhere: no mipmapping,
or no UVs (every pixel reads the same texel).

**Caveats.**

- SwiftShader is a CPU rasterizer: shader compilation, draws and texture uploads cost far more
  than on a GPU. Times are good for comparing trees in the same environment, not as absolute
  figures, and a change that uploads less looks better here than it will on a GPU. Bytes served
  and texture memory don't depend on the environment.
- The mock's cook times and bandwidth are options of `startTexserve` (`cookMs`, `cookNormalMs`,
  `cookSlots`, `workers`, `mbPerS`); defaults follow the figures in `src-tauri/src/texserve.rs`
  and the README.
- The page uses only APIs older trees share (`Viewer.create`, `loadModel`, `Wardrobe`); a ref
  from before them won't run.
