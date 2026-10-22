# Load benchmark

Measures how long a DAZ figure and a worn item take to appear and to finish texturing, with the
app's own viewer and loaders, and compares git refs side by side. It needs no DAZ content, no
Tauri and no GPU, so it runs on a laptop, a CI runner or a cloud container.

```sh
pnpm bench                              # the working tree, warm and cold texture cache
pnpm bench --ref origin/master          # A/B: the working tree against master
pnpm bench --scenario cold --repeat 5   # one scenario, more runs
pnpm bench --ref origin/master --mip-view   # images show which mip level each surface samples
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
