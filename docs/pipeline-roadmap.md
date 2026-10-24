# Rendering pipeline roadmap

The order to refine the pipeline in: the frame stream, the path tracer and its two RTX views, the
rasterizer, deforming figures, loads and wears, and the code around them. Written after the
2026-10-24 review. Each phase names entries in [improvements.md](improvements.md) by title. The
detail, the code and the evidence live there; this file only orders them and says when a phase is
done.

Rules that hold for every phase:

- Measure before and after, with the same scene and the same tools as phase 0. An entry moves to
  the Done table of improvements.md with what was measured, or with *not measured* if nothing was.
- A shader change needs a relink: the DLSS path tracer is embedded in the executable, and Reload
  doesn't rebuild it. Check the executable's time before judging a screenshot.
- Prefer a gate or a fork file to deleting upstream code: every deletion is paid again at each
  upstream merge.

---

## 0. Baseline — done 2026-10-24

`scripts/pipeline-baseline.py` runs it: the renderer headless with the app's texture cache served
by `src-tauri/examples/texserve.rs`, the scene of `samples/nativeTest.fvscene` built over the
protocol (Mirel with her add-ons, the M8 outfit, the Summer Style hair: 2.46 M triangles, 31
materials, 14 meshes), the app's lighting and RTX parameters, and the renderer's own GPU timers
over its MCP tools. Results in `output/baseline/<stamp>/` (`summary.md`, `results.json`,
`native.log`, frames). Run it again after each phase with the same settings. Nsight Graphics is not
installed, so the per-pass split comes from the renderer's profiler sections; Nsight Systems and
Compute are, for when a shader needs ranking inside "Path Trace (RTX)".

RTX 4080, 3840×2160, the saved Render settings: 20 bounces, 64 refine frames, DLSS input **Max**
(native), preset E, volume skin, subdivision 2, 8K textures. Latency is input POST to the frame's
last byte at the stream socket, the browser's decode and vsync not included.

| Measure | RTX moving | RTX still | Real-time |
|---|---|---|---|
| Stream frames/s while orbiting | 41 | — | 56 |
| GPU frame ms, median | 22.1 (trace 7.8, DLSS-RR 13.8) | 41 (trace 52 at 1 spp) | 4.0 (raster pass 3.6) |
| Encode ms | 9.0 (4:2:0, Q92) | 16.8 (4:4:4, Q95) | 11.2 |
| Renderer CPU while orbiting, % of a core | 47 | — | 79 |
| Idle CPU, % of a core (loop still at 57/s, nothing encoded) | — | 15 | 19 |
| Input to frame at the socket, median ms | 53 (paused moving view) | 50 (from a converged still, to a changed picture; see phase 1) | 73 |
| Dial drag at 60 Hz: frames/s, GPU ms, CPU | 9.6, 33 ms, 100% | — | 13, 23 ms, 129% |
| Bone drag at 60 Hz: frames/s, GPU ms | 36, 26.6 ms | — | 56, — |
| Still: 64 frames to converged | — | 5.2 s (81 ms a frame: 52 trace, ~29 OptiX and syncs) | — |

Scene build: figure 1.0 s, 2.6 s with its four add-ons; outfit 0.74 s; hair 4.8 s (JSON parse 1.9 s,
bind 0.53 s, strand directions 0.62 s). Renderer start to first streamed frame 2.3–2.9 s. GPU memory
1.9 GB before, 4.9 GB after the load, 9.2 GB after RTX. 45 texture requests, all cache hits. On a
cold pipeline cache (once per renderer build) entering RTX built the DLSS pipeline on the
application thread in 2.9 s and the first still built the DLSS-off one in 5.7 s.

**Input size Optimal** (the same day, `--set rtxDlssInput=1 --skip-raster --tag dlss-optimal`):
DLSS-RR traces 2560×1440 for the 4K output. The moving frame 22.1 → 10.8 ms (DLSS-RR 13.8 → 6.0,
trace 7.8 → 3.6); the stream 41 → 48 frames a second with the renderer's thread at 110% of a core;
input to frame 55 ms, unchanged; a bone drag 36 → 50 frames a second, a dial drag 9.6 → 14. The
look at Optimal is for the user's eye (the Render tab's DLSS input size); the default stays Max
until it is judged.

What it changes in the order below:

- **DLSS-RR is 14 of the 22 ms of a moving 4K frame; the trace is 8.** The moving view's cost is
  the upscaler at native input and output, not the shader. At Optimal the GPU frame halves and the
  moving view becomes CPU-bound on the renderer's thread (48 frames a second against a 60 Hz pacer):
  the per-frame ImGui build (phase 8), the 33 MB harvest memcpy and the input and HTTP work on that
  thread (phase 3) are what cap it. Whether Optimal's look is acceptable decides whether phase 3
  still needs the "half size while moving" blit.
- **Real-time latency is 73 ms on a 4 ms GPU frame.** Almost all of it is the stream path (pacing,
  the two-frame readback, encode): phase 3 is worth more than its estimate. The unpaced loop after
  a still is why RTX from a still measures 32 ms.
- **A dial drag runs at 10–13 frames a second in both views, CPU-bound** (the renderer's thread at
  100–130% of a core), with the GPU frame up 19 ms in Real-time. Phase 6 should start by timing the
  CPU side of a dial (`fv::timing` on the morph apply) beside the per-group copies.
- **The still is 64 × 1 spp:** a 1 spp frame already takes 52 ms at 4K with volume skin, over the
  adaptive sampler's 33 ms target, so it never grows. OptiX and its syncs are about 36% of each still
  frame; the interval change in phase 1 should take the still from 5.2 s toward 3.5 s.
- **Idle is 15–19% of a core**, not the ~40% the backlog estimated; the idle items drop in priority.
- **Pipeline creation on first use** is a new phase 1 item: 2.9 + 5.7 s of frozen view after every
  renderer build.

## 1. Correctness and one-line fixes — done 2026-10-24

Bugs a user sees today, each a small change. All of them are in the Done table of improvements.md;
the two renderer-side halves (the DLSS sample loop, the denoise schedule) stay in phase 4. Measured
after (`--tag phase1-rtx`): a 64-frame still 5.2 → 4.0 s; input to a new frame from a converged
still 50 ms (the earlier 32 ms was the stale re-encode a touch's quality drop triggered, which is
gone); dial timing in `native.log`: `setMany` 38–41 ms a step, `applyMesh` 15 ms a frame. What
needs your eye in the app: the last frame of a drag and a still's full-chroma frame appearing
without a further move (the boundary), a click leaving a converged still alone, a still that begins
during a wear keeping its catchlights, the two raw frames at the start of a still, and a hidden
window idling the renderer.

What shipped, by its row in the Done table: *The firefly clamp goes with the lighting*; *Skinned
writes wait for the frame before*; *Only a drag or the wheel leaves a still*; *Leaving RTX resets
the stream encoding*; *A repeated frame is re-sent only when the quality rose*; *The newest frame
waits for the encoder*; *A refining still feeds the stream at 20 fps*; *The MJPEG boundary follows
each frame*; *OptiX every other frame*; *Still samples control removed*; *A hidden window drops the
stream*; *Camera topic looked at once per 33 ms*; *Morph topic follows a version*; *Dial timing*.
Still open from this phase, for phase 4: the renderer's halves of *Refine with DLSS ignores Still
samples* (the sample loop as a runtime branch) and of *OptiX denoises every frame at interval 1*
(the schedule, no frame-0 denoise, the final frame denoised).

Done when a still that starts during a wear keeps the app's clamp, a click leaves a converged
still alone, and a drag after a still starts without a full-chroma encode: the last is measured,
the first two wait for a look in the app.

## 2. Merge upstream — M

*Upstream is three commits ahead*. Before any path-tracer or OptiX work, since phases 4 and 5 edit
the same files and c1059f4 brings a denoise schedule and OIDN. Resolve the fork's changes listed
in `native/README.md` one by one; volume skin is the riskiest (75fd8cb changes the volume
medium).

Done when both path-tracer variants build and embed, the renderer's tests pass, and stills of the
same scene before and after the merge match by eye, skin above all.

## 3. Latency and idle work — S–M

The stream, from the GPU to the socket, and the size of the moving view.

- *DLSS Ray Reconstruction at native input is most of a moving frame*: input size Optimal was
  measured before phase 1 (see the baseline's "Input size Optimal" line); what remains is
  *"Half size while moving" must not go through `/size`* as the blit, if the look at Optimal is not
  acceptable or the frame is still DLSS-bound. Judge the look while orbiting by eye before keeping
  either.
- *Readbacks are collected two frames late*: the S variant first (wait on the timeline in
  `onUpdate`).
- *Input and camera are taken before the GPU wait*.
- *Three socket writes per frame, with Nagle on*.
- *An idle view still copies 33 MB 60 times a second*: needs the newest-frame hand-off from phase
  1.
- *Up to 499 unpaced frames after every interaction*: sleep when the frames run out.
- *The pacing sleep may run at the default timer resolution*: check `/stats` first.
- *JPEG encoding costs about a frame at 4K*: measured 9–11 ms while moving, not the limit in
  either view; leave it unless a smaller moving view changes that.

Done when the drag-to-encoded time has dropped by about the two frames the readback costs, and an
idle view uses next to no CPU.

## 4. The renderer owns the RTX policy — M

*The moving/still policy is split between the app and the renderer*. Add `rtx.set` and move the
switch between moving and still into `FvHost`. On that base:

- *Switching between moving and still stalls the queue*: the sample loop as a runtime branch, so
  the variant stays and *Refine with DLSS ignores Still samples* comes back working.
- *Every still restarts adaptive sampling at 1 spp*.
- *OptiX denoises every frame at interval 1* (the schedule from upstream, no frame-0 denoise) and
  *OptiX blocks four times per denoise* (asynchronous, half4 buffers).
- *RTX pipelines are created synchronously on first use*: both variants deferred at start-up.
  Here rather than in phase 1 because it edits `renderer_pathtracer.cpp`, which the merge touches.
- The real refining signal fixes `render.status.refining` for Export.

Done when the switch has no queue wait, the app's `RtxQuality` timer, `touch` and `OPTIONAL` are
gone, and a still is clean in fewer seconds than in phase 0.

## 5. Path tracer per-ray cost — M each

Ranked by the phase 0 capture; this is the expected order.

1. *The volume walk traces a full ray at every scatter*.
2. *Skin runs any-hit on every ray*.
3. *Every texture is sampled at mip 0, on every bounce*: from the second hit on.
4. *Too much state is live across `TraceRay`*.
5. *SER reorders without a hint* and *`ptOptimalShader` is off by default*.
6. *Punctual lights are picked uniformly*, and the fixed 50/50 split in *Smaller items*.
7. *Opacity micromaps for hair and lashes*, also the next try for *Hair shimmers in motion under
   DLSS*.

Done when GPU ms per moving frame and the time to a clean still have both dropped against
phase 0, and stills match the earlier ones by eye apart from noise.

## 6. Deforming figures — M–L

What a dial drag and a bone drag cost. Measured 2026-10-24 (phase 1's `[fv-time] dial`): a dial
step is 38–41 ms of `MorphSet::setMany` and 15 ms of `applyMesh` on the application thread, so the
CPU, not the GPU, sets the 10–13 frames a second; split `setMany` before cutting anything.

1. *Every material group is a full copy of its mesh*. First, because it multiplies every item
   after it.
2. *Vertex uploads stage whole buffers*, *Every reconcile re-skins and refits everything*.
3. *BLAS refits run one at a time*, *Deforming BLASes are only ever refit*.
4. *Previous positions are copied for every deforming primitive*, *Editable sessions never
   compact*.
5. *A dial step evaluates the whole formula graph on the render thread*: time it first.
6. *Tangents that follow a shape dial*.

Done when the ms per frame of a dial drag and a bone drag on a dressed figure have dropped against
phase 0, and GPU memory for the scene is lower.

## 7. Loads and wears — M–L

- *Every load generates tangents for the whole scene on the render thread*: tangents in
  `buildGltf`.
- *Every composition builds every figure again* and *Cameras, lights and empty props compose too*
  (both under *The scene of props*).
- *Every texture staged at once on load*, *A figure loaded on a cold texture cache keeps its
  source images*.
- *Wearing an item reloads the whole scene*, only if the numbers after the above still justify an
  incremental wear.

Done when a wear's time on the render thread has dropped against phase 0.

## 8. Structure — M

- *Headless builds the whole ImGui UI every frame*: one early return that keeps the camera
  animation.
- *`fv_host.cpp` is one Impl for everything*: split along its seams, after phase 4.
- *Smaller* under *Open: structure*: one source for each parameter.

These can run beside any phase; the ImGui gate is worth doing early, since it is one hunk.
