# Path guiding for stills: plan

Asked 2026-11-07 ("let's try item 1"). The renderer learns, as a still refines, which directions
light arrives from in each part of the scene, and aims a share of its bounce rays there.

## Result (2026-11-07): built, measured, taken out

The design below was built (steps 1 and 2) and measured. Measured with a side copy of the renderer
while the user's app shared the GPU, so the times are rough.

| Case | Noise against unguided | Time per still | Brightness |
|---|---|---|---|
| 1TEST, 1280x827, 128 spp, guide on (roughness cut 0.25) | -3% (-9% away from the specks; the specks unchanged) | +18% (5.15 to 6.1 s) | -0.24% |
| 1TEST, glossy surfaces guided too (cut 0 or 0.1) | -2%; specks unchanged | +18% | -0.7% |
| DamagedHelmet, studio HDRI, 512x512, 256 spp, clamp off, cut 0.25 | +5% | | +0.004% |
| The same, glossy surfaces guided too | 3x | | +0.01% |

What the numbers say:

- **The guide is unbiased.** With the firefly clamp off, the helmet's brightness agrees within the
  seeds' own spread (0.02%). 1TEST's darkening is the still clamp's: half the rays leave the BSDF's
  own directions, so those samples carry twice the light and more of them cross the clamp.
- **The specks are too rare to learn from.** In 1TEST they are about one sample in 35,000. A cell
  trains on about 16,000 samples a still (a pixel's first sample a frame, about 1,000 pixels a cell),
  so most cells never see one. Training on every sample would give about 8x more, still marginal.
- **Glossy surfaces get worse.** The guide ignores the BSDF, so on a glossy surface it takes rays
  away from the reflection the BSDF would draw. That is why the 0.25 roughness cut exists, and it is
  also why the specks' surfaces (the sofas, the floor, the chains) are left out.

Not shipped: taken out of the renderer at the user's ask the same day. The code survives only as a
patch in that session's scratchpad (path_guiding.patch), which is temporary. What could change the verdict: product guiding (the guide times the BSDF), or keeping what
was learned across stills of the same view. Both are Hard, and neither helps a path seen once a still.

## The problem it is for

1TEST (the candle-lit club), measured 11-07:

- 0.37% of the pixels carry 55% of the raw error: saturated blue and red specks.
- They are light from small bright emitters (flames, bulbs) that reaches a matte surface by way of a
  glossy reflection or a refraction.

What the renderer already handles:

- Clear glass passes shadow rays.
- Frosted bulbs sample the light inside them.

What it does not: a ray bouncing off a wall reaches the one spot of a glossy surface that mirrors a
flame only by chance. 256 samples took the noise down just 31%. A tighter clamp was rejected, since
it darkened the caustics.

## Design

Stills only: not on DLSS frames, not in the moving view.

1. **Where it guides.** Surface vertices that meet all of these:
   - rough: no lobe smoother than a set roughness, so there is no near-mirror to mix with;
   - opaque: no transmission;
   - not hair, not inside a skin walk or a volume, not thin scatter;
   - among the path's first 3 surface bounces.

   A guided vertex samples and evaluates the whole lobe mixture, as `ePtLobeMixture` does.
2. **What it learns.**
   - Per spatial cell, a 16x16 equal-area histogram of the light arriving from each world
     direction: cylindrical mapping, 256 bins of 0.049 sr each.
   - The cells live in a hash table of 32768 slots. A cell's key is the position, quantized at a
     size that doubles with the distance from the camera, plus the dominant axis of the shading
     normal (the two sides of a wall stay apart).
3. **Training.**
   - Each guided vertex records its cell, its direction's bin, the sample's pdf and the path's
     throughput.
   - Light the path gathers after that vertex (`addRadiance`) is credited back to it, summed in
     registers. A vertex's own light sample is not credited, since it arrived from another direction.
   - At the path's end, each record makes one atomic float add of radiance/pdf to its bin and one to
     its cell's sample count.
4. **Sampling.**
   - One-sample MIS between the BSDF (probability 1 - a) and the guide (a = 0.5 once the cell has
     enough samples, 0 before).
   - The mixture pdf a·g + (1 - a)·b is used everywhere a pdf is: the throughput, the MIS weight of
     an emitter the ray hits (`lastSamplePdf`), and the light sample's MIS weight (g read at the
     light's direction).
5. **Refresh.**
   - A compute pass between frames copies the training sums into the sampling histogram (normalized,
     with row sums for two-step sampling) at 4, 8, 16, 32 and 64 samples, then every doubling.
   - Training goes on over the whole still. Everything resets with the accumulation.
6. **Unbiased.** The guide only changes where samples go, and the mixture keeps the BSDF's support,
   so the image is the same in expectation. Step 3 checks that the mean brightness is unchanged.

**Memory:** 32768 cells x (256 + 256 + 17) floats, about 69 MB, allocated only while it is on.

**GPU feature:** `VK_EXT_shader_atomic_float` (`shaderBufferFloat32AtomicAdd`), optional. Without
it, guiding stays off.

## Steps

1. **Shared math, unit-tested** (Easy).
   - A Slang and C++ header holding: the direction-to-bin mapping and its pdf (which must integrate
     to 1); two-step sampling (row, then bin); the cell key and its probe; the mixture pdf.
   - gtests run the same code the shader runs, as `clear_crossing.h.slang` does.
2. **Renderer** (Hard).
   - The hash table and histogram buffers, and the refresh pass.
   - The shader's training and sampling, behind `ptPathGuiding` (off by default). Stills only.
3. **Measure** (Moderate; about 10-15 minutes of renders on an idle GPU).
   - 1TEST at the user's Render tab, 1280x827, with `noise_1test.py` (11-07): error against the
     4096-sample reference, and seed-to-seed noise at equal time, guiding on vs off.
   - The mean brightness must be unchanged.
   - Cost per sample on 1TEST and on a daylight scene (6TEST or 7TEST), where guiding should gain
     little.
4. **Ship or drop.**
   - If it pays: a Render tab switch, on by default if it helps everywhere or costs next to nothing,
     with a protocol bump.
   - If it doesn't: the numbers go here, and it stays off or comes out.

## Risks

- **Cost per sample:** the cell lookup, the 32-load histogram walk, and contention on the atomics
  of the brightest bins. If training every path costs too much, train on a share of them.
- **Coarse bins:** at 0.05 sr, a bin is wider than a flame seen from across a room. A
  bin-sized lobe still concentrates the rays several times over. If that helps but not enough, the
  follow-up is a finer adaptive structure: a quadtree per cell, as in Müller et al. 2017, or a
  mixture of von Mises-Fisher lobes.
- **Early refreshes are noisy:** a cell trained on a few samples can point at a fluke. The
  sample-count threshold before a is raised guards against it.

## Out of scope

The moving view (DLSS frames), haze and volumes, hair, skin walks, and choosing which light a light
sample picks (the light tree's job).
