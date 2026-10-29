# Rendering pipeline roadmap

The order to refine the pipeline in: the frame stream, the path tracer and its two RTX views, the
rasterizer, deforming figures, loads and wears, and the code around them. Written after the
2026-10-24 review. Each phase names entries in [improvements.md](improvements.md) by title. The
detail, the code and the evidence live there; this file only orders them and says when a phase is
done.

Rules that hold for every phase:

- Measure before and after, with the same scene and the same tools as phase 0. An entry moves to
  the Done table of improvements.md with what was measured, or with *not measured* if nothing was.
  `python -I scripts/baseline-gate.py <run> <baseline-run>` says whether a run regressed beyond the
  noise against the phase-end run of the same view (exit 1 and the measures it names).
- A shader change needs a relink: the DLSS path tracer is embedded in the executable, and Reload
  doesn't rebuild it. Check the executable's time before judging a screenshot.
- Prefer a gate or a fork file to deleting upstream code: every deletion is paid again at each
  upstream merge.

---

Every run's numbers are on one page: `output/baseline/index.html` (regenerated after each run and
by `python -I scripts/baseline-report.py`; open it from the folder). It has the metrics over all
runs, any two runs side by side with their deltas, their saved frames with a difference heatmap
(precomputed for consecutive runs; `--diff A B` for any other pair, or serve the folder with
`python -m http.server -d output/baseline 8765` for live comparisons), and each run's details.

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

## 2. Merge upstream — done 2026-10-24

*Upstream merged* in the Done table of improvements.md: `vk_gltf_renderer` b66fdcf and
`nvpro_core2` 471b5df, protocol 3. Seventeen renderer files conflicted; the fork's changes from
`native/README.md` were re-applied one by one, our scatter shadow rules on upstream's restructured
`getShadowTransmission`, the shadow catcher with the hit's ray offset, our two path-tracer flags
renumbered after upstream's new ones. Measured after (`--tag phase2`, same scene and settings as
`phase1-rtx`): the still before and after match (pooled 96×54 mean difference 0.1/255, 0.25 on
the face, no cell over 6); a 64-sample still 4.0 → 2.5 s, its frames 48.5 → 20.7 ms; the moving
frame 22.1 → 23.9 ms GPU and 41 → 40 fps, not attributed (the per-pass timers were missed in that
run; phase 5's capture will tell); input to frame 58 → 66 ms moving over six trials spread 56–78,
50 → 54 from a still. A renderer update now compiles three pipelines on a cold cache, 7.5–8.4 s
each. What needs your eye in the app: the still, skin above all, next to the phase 1 still
(`output/baseline/20261024-220611-phase2/still-phase1-vs-phase2.jpg`, left before, right after;
`still-diff-x8.jpg` is the difference times eight), and the first switch to a still after the
update, which freezes for about 8 s once.

What upstream brought that changes the plan: the sample loop is a runtime count and the renderer
counts its accumulation in samples (`ptMaxSamples`, `optixAutoDenoiseSpp`); `AutoDenoiseSchedule`
denoises at sample multiples and the final image, with no frame-0 denoise above 1 spp; and the
DLSS → OptiX/OIDN hand-off (`DenoiserHandoff`, `dlssHandoffSpp`) keeps DLSS's image while the
accumulation's first denoises come in, with `dlssEnable` left on and no variant swap. Phase 4
shrinks to adopting the hand-off and moving the timer; see its list. `logPipelineStatistics`
gives phase 5 register and spill counts per stage.

Done when both path-tracer variants build and embed, the renderer's tests pass, and stills of the
same scene before and after the merge match by eye, skin above all: the first two hold, the
numbers say the third does, your eye decides.

## 3. Latency and idle work — done 2026-10-24

The stream, from the GPU to the socket. In the Done table of improvements.md: *Readbacks are
collected as the GPU finishes them*, *Input is taken after the GPU wait*, *An idle loop runs at
10 fps*, *One socket write per frame*, *The pacing sleep at 1 ms*. Measured after (`--tag phase3`
and `phase3-raster` against `phase2`, 4K): input to frame at the socket, Real-time 73 → 41 ms,
RTX moving 66 → 56 ms, from a still 54 ms both times (that one waits on the renderer's variant
swap, phase 4); a converged RTX still 57 → 10 loop iterations a second and 16 → 5% of a core, a
static Real-time view 57 → 10 and 20 → 8%. What needs your eye in the app: a static view staying
responsive, the first frame after an idle (a click, a wheel notch, a slider in the Render or
Lighting tabs) arriving without a hitch, and the Real-time view showing every scene and lighting
change although the rasterizer now draws only when something is dirty.

Left open, with their entries: *Readbacks: the encoder reads the mapped buffer itself* (the
memcpy, M); *An idle view still copies 33 MB ten times a second* (an image counter in the
renderer, so the loop can sleep until a request); the DLSS frames counted as refining, in *Up to
499 unpaced frames after every interaction* (phase 4, with the hand-off); *"Half size while
moving" must not go through `/size`* if the look at DLSS input size Optimal is not acceptable
(judge by eye); *JPEG encoding costs about a frame at 4K*, 9–11 ms while moving, not the limit.

Done when the drag-to-encoded time has dropped by about the two frames the readback costs, and an
idle view uses next to no CPU: 32 ms off the Real-time latency, 5–8% of a core idle.

## 4. The renderer owns the RTX policy — done 2026-10-24

In the Done table of improvements.md: *The renderer owns the switch between its views*, *Adaptive
sampling keeps half its count across stills*, *The DLSS still stays at one sample per pixel*, *The
denoise schedule is upstream's*; *Up to 499 unpaced frames after every interaction* closed with
the first (a DLSS-rendered view is never refining, so its frames are paced). Upstream's hand-off
carried most of it; the fork added the half-second delay (`dlssHandoffDelayMs`: upstream hands off
the frame after frame 0, which with input slower than frames turned every one-frame pause into an
accumulation and a denoise), held the delay's DLSS frames out of the accumulation's counts (they
ended stills at 41–51 of 64 samples), put the thin preview on DLSS frames only (`scatterAsThin 2`)
and the stream's still quality on the renderer's own still state. Measured after (`phase4` against
`phase3`, 4K): a 64-sample still 2.9 → 2.2 s from the view's stop, no variant swap or queue wait,
the moving frame as phase 1 (trace 9.4 ms, DLSS 13.6); input to frame within phase 3's spread.

What needs your eye in the app: the blend from DLSS's soft image into the denoised accumulation
after a view stops (a crossfade over about a second; a focus-pull feel would be the thing to say),
the still's look against phase 3's (`output/baseline/20261024-232218-phase4/still-phase3-vs-phase4.jpg`,
left before, right after), the thin-preview-to-volume skin change at the hand-off, and the first
drag after a long still (see the new latency entry *The first frame after a long still takes a
quarter of a second*: 260 ms in the harness).

Left for later, with their entries: *RTX pipelines are created synchronously on first use* (three
creations of about 8 s on a cold cache after a renderer update; since done, warmed at start-up:
improvements.md Done, *RTX pipelines warmed at start-up*), *OptiX blocks four times per denoise* (asynchronous,
half4 buffers; 27 ms of GPU and 7 ms of CPU wait per denoise today), and *The app still hands two
refine modes their still* (structure).

Done when the switch has no queue wait, the app's `RtxQuality` sends nothing for the default still,
and a still is clean in fewer seconds than in phase 2: all three hold; `touch` stays for the badge
and the two app-driven modes.

## 5. Path tracer per-ray cost — done 2026-10-24, what paid

Measured with `--quick` runs (the moving orbit and the still only, `--param` for a renderer
parameter) on the dressed figure at 4K, each change on its own against the run before it. The
first base run was an outlier (the still at 37 ms a frame against 20 in every other run); every
comparison below is against a repeated base.

- *The volume walk traces a full ray at every scatter*: done, the one that paid. The still's trace
  19.9 → 12.0 ms a frame, 2.10 → 1.62 s to 64 samples, the image unchanged (0.03/255). In the
  Done table as *The volume walk traces only to its next scatter*.
- *Skin runs any-hit on every ray*: measured, nothing; rejected (Checked and rejected).
- *SER reorders without a hint*: measured, nothing; rejected. SER itself is a third of the trace.
- *`ptOptimalShader` is off by default* and *Every texture is sampled at mip 0*: measured at about
  10%, within the noise; left as they were, with the numbers in their entries.
- A denoise interval of four samples: nothing, the hand-off's doublings are the only denoises
  while it lasts the whole cap; rejected with the numbers.
- Not tried, with their entries: *Too much state is live across `TraceRay`* (the guide scratch at
  the first hit, the thin flag as a specialization constant; M, needs a capture to size), *Punctual
  lights are picked uniformly* (the app's scenes light with the sun and the environment), *Opacity
  micromaps for hair and lashes* (the likely next large win now that skin is cheap: hair's any-hit
  is what remains in the trace; M as an export step).

What needs your eye: the still against the one before the walk change, in
`output/baseline/<p5-walk run>/still-base2-vs-walk.jpg` (left before, right after) and
`still-diff-x8.jpg`; the numbers say identical.

Done when GPU ms per moving frame and the time to a clean still have both dropped against phase 0,
and stills match the earlier ones by eye apart from noise: the still is 5.2 s (phase 0) →
1.6 s; the moving frame is DLSS-bound at 23 ms (input size Max) as in phase 0, its trace 9 ms.

## 6. Deforming figures — done 2026-10-25

What a dial drag and a bone drag cost. Measured with the harness's `--drags` (a 12 s dial drag and
a 12 s bone drag in each view, the deforming frame's timers, the held-pose frames kept) on the
dressed figure at the scene camera (head and shoulders; the runs before 2026-10-25 measured a
framed torso view through a camera race the harness now avoids, so phase 0's drag numbers are not
directly comparable). Each step on its own against the run before it; frames compared at the
run-to-run noise floor (held-pose frames differ by ~0.6/255 between identical builds).

- Step 0, the split: the dial step was the per-mesh morph flush (deltas and a full normal weld for
  each of 13 meshes), not the formula graph (0.9 ms). The flush now runs its meshes side by side:
  setMany 40 → 21 ms.
- Step 1, *Every material group is a full copy of its mesh*: one vertex set per mesh, shared by its
  groups' render primitives. Scene GPU memory 1084 → 923 MB, RSS −270 MB, the skin pass 8.1 → 2.4 ms.
- Step 2, *Vertex uploads stage whole buffers*: the host uploads a mesh once per set and a sparse
  upload stages only its runs. applyMesh 15 → 5 ms; raster dial 15.8 → 29.8 fps.
- Step 3, *BLAS refits run one at a time*: batched. AS update 2.9 → 1.0 ms.
- Step 4, the flush again: the full weld and a large target's deltas in parallel chunks, in the
  serial order. setMany 20 → 11 ms; raster dial 25 → 41 fps, RTX dial 12 → 14, RTX bone 14.7 → 15.8.
  *A dial step evaluates the whole formula graph*: not the cost; pose coalescing rejected (one
  message a frame).
- Step 5, *Every reconcile re-skins and refits everything*, *Previous positions are copied for
  every deforming primitive*: a task whose inputs did not change is skipped, only written sets are
  refit, previous positions are copied only under DLSS. the bone drag's reconcile 1.13 → 0.50 ms (Morph or Skin 0.32 → 0.16, AS update 0.84 → 0.33: the meshes the dragged bone does not reach are skipped); the dial drag unchanged, every mesh changing each step
- Step 6, the GPU dForce solver: brought up by the dForce work of the same days (commits
  `380afa5`, `ecdbf98`, `55c1486`; the Done rows *dForce GPU solver, brought up* and *Cloth on any
  worn item*): it drapes as the CPU solver does at a third of the time a frame and is the default
  build. What it still lacks is the entry *The GPU solver's gaps*. Every drape reaches the GPU
  through the same morph → `applyMesh` → upload path a dial uses, so steps 1–4 sped it up too.
- Left, with their entries: *Deforming BLASes are only ever refit* (the bone drag is hair-bound;
  now *rebuilt only when asked*), *Editable sessions never compact* (since done: static BLASes
  compacted), *Tangents that follow a shape dial*, and the new entry on the
  dial step's remaining cost (the body's small targets add serially; `applyMesh` copies 1.7 M
  vertices a frame).

Phase-end full runs (`output/baseline/20261025-105116-p6-full-frame`, the host's framing of the
whole figure, `--view frame`; `20261025-104237-p6-full`, the scene camera): at the framed view the
RTX moving frame is 23.9 ms (DLSS-bound, 23.1 in phase 4), the still 1.57 s to 64 samples (1.62 in
phase 5), the RTX dial drag 12 → 31 frames a second and the bone drag 34 → 37, the Real-time dial
9.5 → 39, input to frame 56 ms RTX and 40 ms Real-time (57 and 42); scene GPU memory 561.5 → 483.3 MB
with the wardrobe as it is now. The view the runs before 2026-10-25 measured (the clothing's framing
from the compose race, a torso crop) cannot be reproduced, so the step-by-step numbers above, all at
the scene camera against the run before, are the evidence; at the scene camera the RTX frame is the
hair's (72 ms moving, 14 frames a second; the still 3.8 s), the next target (opacity micromaps).

What needs your eye: a dial and a bone drag on the dressed figure in both views (seams between
material groups, hair, no tearing: the groups now read one set of buffers and one tangent), and a
dForce garment in settle and live mode.

Done when the ms per frame of a dial drag and a bone drag on a dressed figure have dropped against
phase 0, and GPU memory for the scene is lower: a dial step 55 → 17 ms of application thread
(setMany 40 → 11, applyMesh 15 → 5), the raster dial 15.8 → 41 frames a second at the scene camera,
the deforming frame's reconcile 11.5 → 3.2 ms; scene GPU memory 1084 → 923 MB.

## 7. Loads and wears — done 2026-10-25

What a wear costs, split first (step 0: `[fv-time]` scopes for the worker and the render thread, a
`wear summary` line, the results page's Load group), then taken apart step by step, each with its
harness run, the `fv_parity` dump within the run-to-run floor (1.6e-5) and the frames unchanged:

1. DSON parsed by SAX, the tables streamed into `Rows`: the hair's 76 MB geometry 1768 → 807 ms.
2. Parsed files of 2 MB and more cached on disk (`<cacheDir>/dson`): the same file 807 → 149 ms warm.
3. A wear's textures decoded on its worker, taken ready by the reload: outfit `loadModel` 181 → 124 ms
   (warm file cache; cold, 228 ms of decode had been on the render thread).
4. Strand directions: one weld per hair mesh, the votes in parallel chunks: 557 → 277 ms.
5. Followers projected and Morphs folders listed on the worker: commit on the render thread, outfit
   141 → 44 ms, hair 139 → 26.

Harness scene (Mirel, the G9 add-ons, the SITB outfit, the strand-hair bob), framed view,
`20261025-120809-p7-step0` → `20261025-140556-p7-full` (parsed cache warm, `--set rtxRefine=true`):

| | step 0 | phase end |
|---|---|---|
| Hair wear, wall (harness) | 3.91 s | 1.84 s |
| Hair wear, worker | 3494 ms (parse 1768, bind 515, strands 573) | 1503 ms (cached read 149, bind ~500, strands 335) |
| Hair wear, render thread | 199 ms (wearBase 106, commit 93) | 136 ms (wearBase 20, commit 116; 26–28 in the three runs before) |
| Outfit wear, render thread | 210 ms (commit 209) | 56 ms (wearBase 18, commit 38) |
| Outfit `loadModel` | 375 ms (17 images decoded, 228 ms, cold) | 81 ms (17 prefetched) |
| `Figure::load` Mirel | 574 ms | 514 ms (index morphs 183 untouched) |
| `fv_parity` native_test | 3.17 s (after step 1) | 3.07 s cold, 2.31 s warm |

Against the done statement: the hair wear's wall 5.1 → 1.8 s (target ≤ 2.4, ≤ 1.6 warm), its render
thread about 600 → 310 ms with the compose (target ≤ 400), the outfit's commit ≤ 50; the figure load
missed its 450 ms (the morph-folder index is where the rest is).

Tried and dropped: starting the bind's ring search at the first ring with an acceptable triangle
(hair search 480 ms without, 491 with: the cost is the closest-triangle work itself). Left with
numbers: tangents in `buildGltf` (6–24 ms a load now), the composer's buffer copies (`merge` 5–13 ms),
the hair's `wearBase` hop (20–100 ms of waiting for the previous compose; the parse could start before
it), compose reuse for an unchanged figure (one-figure scene: nothing to reuse), an incremental wear.

Caveats of the runs: the phase 6 reference `20261025-105116-p6-full-frame` saved an RTX frame as
its `raster.jpg` (a harness race, improvements.md *The harness saved an RTX frame as raster.jpg*), so
its raster differs by 2.5/255 while step 0's is identical to the end's; its scene also differs (2010
morphs; 2097 since);
the app's Render settings changed mid-phase (Refine off), hence the pin; and the still's GPU frame
went 10.9 → 20.5 ms in the exes built after 13:46 while "Path Trace (RTX)" stayed at 10.5: that
came with the renderer's DLSS commit 7d203a8 (another session), not with this phase. *Checked
2026-10-28:* likely a change in what was measured, not a slower still: across the commit the time from
the stop to the still's end held (off 1.53 → 1.54 s, last frame 1.60 → 1.56 s) while the refining-on
mark moved 0.61 → 0.06 s, so the timed window took in the hand-off delay's DLSS frames.

## 8. Structure — M

- *Headless builds the whole ImGui UI every frame*: one early return that keeps the camera
  animation.
- *`fv_host.cpp` is one Impl for everything*: split move-only along its seams (done, see
  improvements.md); moving each area's commands into its own file is still open.
- *Smaller* under *Open: structure*: one source for each parameter.

These can run beside any phase; the ImGui gate is worth doing early, since it is one hunk.
