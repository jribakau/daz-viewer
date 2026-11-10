<script lang="ts">
  // The Render tab: how well the renderer draws, and what that costs. RTX's quality, the detail a
  // model loads at, and the GPU memory the scene holds. Where the library and the caches are is in
  // Preferences.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import Slider from './Slider.svelte'
  import type { Settings } from '../lib/ipc'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import { gpuMemoryBar } from '../lib/native/quality'

  const S = $derived(app.settings)
  const memory = $derived(gpuMemoryBar(native.topics))

  /** A setting the renderer loads with: it takes it for the next load. */
  function loadSetting(patch: Partial<Settings>) {
    app.updateSettings(patch)
    native.applySettings().catch((e) => app.notify(`Render settings: ${(e as Error).message ?? e}`, 'error'))
  }

  function rtxSet(patch: Partial<Settings>) {
    app.updateSettings(patch)
    native.rtx.applySettings()
    // the skin model and solid glass change materials: the renderer lowers them again
    if ((patch.rtxSkinMode !== undefined || patch.rtxSolidGlass !== undefined) && native.base) native.setSkin().catch(() => {})
  }

  // choices rather than sliders: a long linear slider is too easy to drop to its minimum
  // 32: Ray reconstruction over the final image may need fewer samples than the denoisers before it (the user judging it, 11-07)
  const REFINE_FRAMES = [32, 64, 128, 256, 500, 1000, 2000, 4000].map((n) => ({ value: n, label: String(n) }))
  const DLSS_STILL_SAMPLES = [2, 4, 8, 16].map((n) => ({ value: n, label: String(n) }))
  // DLSS's modes, by the share of the view's width and height traced (Dlss::Quality)
  const DLSS_QUALITY = [
    { value: 1, label: 'DLAA (100%)' },
    { value: 2, label: 'Quality (67%)' },
    { value: 3, label: 'Balanced (58%)' },
    { value: 4, label: 'Performance (50%)' },
    { value: 5, label: 'Ultra Performance (33%)' },
  ]
  const DLSS_PRESET = [
    { value: 3, label: 'F (RR2, newest)' },
    { value: 2, label: 'E (transformer)' },
    { value: 1, label: 'D (transformer)' },
    { value: 0, label: 'Default' },
  ]
  const REFINE_WITH = [
    { value: 'accumulate', label: 'Accumulation' },
    { value: 'dlss', label: 'DLSS, more samples' },
  ]
  const MOVING_BOUNCES = [
    { value: 0, label: 'Same as Max bounces' },
    { value: 8, label: '8' },
    { value: 6, label: '6' },
    { value: 4, label: '4' },
    { value: 3, label: '3 (fastest)' },
  ]
  const GLASS = [
    { value: 16, label: '8 panes' },
    { value: 8, label: '4 panes' },
    { value: 4, label: '2 panes' },
    { value: 2, label: '1 pane' },
    { value: 0, label: 'None (fastest)' },
  ]
  const MOVING_HAIR = [
    { value: 'fast', label: 'Fast' },
    { value: 'full', label: 'Full' },
  ]
  const STILL_QUALITY = [
    { value: 'balanced', label: 'Balanced' },
    { value: 'fast', label: 'Fast' },
    { value: 'exact', label: 'Exact' },
  ]
  const SKIN = [
    { value: 'measured', label: 'Measured' },
    { value: 'volume', label: 'Volume (Iray)' },
    { value: 'thin', label: 'Surface' },
  ]
  const SUBDIVISION = [
    { value: 0, label: 'Off (base mesh)' },
    { value: 1, label: 'Level 1' },
    { value: 2, label: 'Level 2 (as DAZ renders)' },
  ]
  const TEXTURE_SIZES = [
    { value: 1024, label: '1024' },
    { value: 2048, label: '2048' },
    { value: 4096, label: '4096' },
    { value: 8192, label: '8192 (full)' },
  ]
  const MAX_PIXELS = [
    { value: 1, label: '1 MP' },
    { value: 2.3, label: '2.3 MP (1080p)' },
    { value: 3.7, label: '3.7 MP (1440p)' },
    { value: 8.3, label: '8.3 MP (4K)' },
    { value: 0, label: 'Full (device pixels)' },
  ]
</script>

<Section title="RTX" id="render.rtx" tip="Applies live. While you orbit or edit, DLSS builds each frame from one sample per pixel; once the view is still, refining converges it.">
  <Slider
    label="Max bounces"
    title="Bounces the still takes, and the moving view when Moving bounces is Same. A white room keeps about 6 tenths of its light at 8 bounces and almost all at 32. Most paths end long before the limit, so more bounces cost time only where light keeps bouncing, as in a bright room. Hair and clear glass have their own"
    value={S.rtxMaxBounces}
    min={1}
    max={64}
    step={1}
    digits={0}
    oninput={(v) => rtxSet({ rtxMaxBounces: v })}
  />
  <SelectField
    label="Moving bounces"
    title="Bounces while the view moves. Fewer is faster and loses a little of the light that bounces around a room or under the hair; the still always takes Max bounces. Clear glass has its own allowance (Clear glass), so a wall of panes stays see-through"
    value={S.rtxMovingBounces}
    options={MOVING_BOUNCES}
    onchange={(v) => rtxSet({ rtxMovingBounces: +v })}
  />
  <SelectField
    label="Clear glass"
    title="Panes of clear glass a path sees through before their surfaces count as bounces, in the moving view and the still; a pane has two surfaces. With too few, a pane behind another goes dark while the view moves. It costs only where glass is on screen, for drawing what is behind it: a glass-walled office at 3 moving bounces took 13 ms a frame with None, 18 with 1 pane, 21.5 with 2 and 22.6 with 4"
    value={S.rtxGlassBounces}
    options={GLASS}
    onchange={(v) => rtxSet({ rtxGlassBounces: +v })}
  />
  <SelectField
    label="Moving hair"
    title="Hair while the view moves. Fast ends each path at its fourth hair fibre and stands in for the rest of the lock's light: about 1 ms a frame faster where long hair fills the view, its shadowed lengths a little darker. Full traces on through the lock. The still always traces the full hair"
    value={S.rtxMovingHair}
    options={MOVING_HAIR}
    onchange={(v) => rtxSet({ rtxMovingHair: v as 'fast' | 'full' })}
  />
  <Switch
    label="Bounce cache"
    title="While the view moves, a path stops at the first surface it reaches after a rough bounce and takes that surface's light from a cache kept in the scene: a quarter to a third off a moving frame inside a room (an apartment close-up 19 to 14.5 ms, a night club 23 to 16), nothing under an open sky. What you see directly, in mirrors and through glass is still traced, and the still never uses it. An approximation: bounced light is a few centimetres coarse and follows a changed light over some frames. The first time it is switched on the renderer builds its shader for about a minute, drawing without it meanwhile"
    checked={S.rtxBounceCache}
    onchange={(on) => rtxSet({ rtxBounceCache: on })}
  />
  <Switch
    label="Refine when still"
    title="Once the view stops, accumulate samples into a converged image: with the denoiser the renderer takes over from DLSS the next frame and blends the denoised image in as the samples come; otherwise it leaves DLSS half a second later"
    checked={S.rtxRefine}
    onchange={(on) => rtxSet({ rtxRefine: on })}
  />
  {#if S.rtxRefine}
    <SelectField
      label="Refine with"
      title="Accumulate: add up samples into a converged image. DLSS: stay on Ray Reconstruction, which keeps its history while the view is still, with more samples per pixel"
      value={S.rtxRefineMode}
      options={REFINE_WITH}
      onchange={(v) => rtxSet({ rtxRefineMode: v as 'accumulate' | 'dlss' })}
    />
    {#if S.rtxRefineMode === 'dlss'}
      <SelectField label="Refine samples" title="Samples per pixel the still takes in all, a few each frame (Samples a frame)" value={S.rtxMaxFrames} options={REFINE_FRAMES} onchange={(v) => rtxSet({ rtxMaxFrames: +v })} />
      <SelectField
        label="Samples a frame"
        title="Samples per pixel each frame traces once the view has held still, up to as many as fit a short frame (so a drag never waits behind one), all through the pixel's point Ray Reconstruction is given: they take noise out of the light it is handed, so it smooths less away. The still takes Refine samples in all, in fewer frames; a moving frame traces one"
        value={S.rtxDlssStillSamples}
        options={DLSS_STILL_SAMPLES}
        onchange={(v) => rtxSet({ rtxDlssStillSamples: +v })}
      />
    {:else}
      <SelectField label="Refine samples" title="Samples per pixel accumulated while refining, one a frame" value={S.rtxMaxFrames} options={REFINE_FRAMES} onchange={(v) => rtxSet({ rtxMaxFrames: +v })} />
      <SelectField
        label="Still quality"
        title="When a pixel of the still stops sampling. Balanced: after at least 128 samples, once its noise is small for its brightness; at 256 refine samples about 40% sooner than Exact on a lit portrait and 15% in a dim room lit by small lamps, with the skin's pores kept. Fast: after at least 64, sooner again (about 60% and 25%), but the denoiser then smooths away fine detail such as pores, and a dim room's shadows can come out a little patchy. Exact: every pixel takes every sample"
        value={S.rtxStillQuality}
        options={STILL_QUALITY}
        onchange={(v) => rtxSet({ rtxStillQuality: v as 'fast' | 'balanced' | 'exact' })}
      />
      <Switch
        label="Denoise"
        title="DLSS Ray Reconstruction over the refined image, every 8 samples per pixel and at the end, taking over from DLSS the frame after the view stops; skin and fine texture keep their detail"
        checked={S.rtxDenoise}
        onchange={(on) => rtxSet({ rtxDenoise: on })}
      />
      {#if S.rtxDenoise}
        <Slider
          label="Keep detail"
          title="Share of the raw accumulation mixed back into the denoised image, rising to this by the last refine frame. 0 is fully denoised, which smooths skin pores and hair"
          value={S.rtxDenoiseBlend}
          min={0}
          max={1}
          step={0.05}
          digits={2}
          oninput={(v) => rtxSet({ rtxDenoiseBlend: v })}
        />
      {/if}
    {/if}
  {/if}
  <SelectField label="DLSS mode" title="DLSS Ray Reconstruction's mode while the view moves: the share of the view's resolution it traces before upscaling" value={S.rtxDlssQuality} options={DLSS_QUALITY} onchange={(v) => rtxSet({ rtxDlssQuality: +v })} />
  <SelectField label="DLSS preset" title="Ray Reconstruction network. F is DLSS 4.5's model, the newest and the SDK's own default; E and D are the older transformer models, lighter on the GPU" value={S.rtxDlssPreset} options={DLSS_PRESET} onchange={(v) => rtxSet({ rtxDlssPreset: +v })} />
  <SelectField
    label="Skin"
    title="Measured: once the view is still, light random-walks under the skin as it does in measured human skin, coloured by the skin map, so pores soften and shadow edges, ears and fingers glow red (the moving view uses the surface model; the Material tab's Scatter distance tunes it). Volume: the same walk with the figure's own Iray scattering and absorption, much denser. Surface: the translucent share scattered at the surface, in both views"
    value={S.rtxSkinMode}
    options={SKIN}
    onchange={(v) => rtxSet({ rtxSkinMode: v as 'thin' | 'volume' | 'measured' })}
  />
  {#if S.rtxSkinMode === 'measured'}
    <Switch
      label="Skin at its map"
      title="Measured skin lit from the front comes back at its skin map's colour, as the moving view shows it. Off, the map is the skin's colour averaged over every direction light comes from, so face-on the still is 6-15% darker than the map, most in blue. On, seen at a slant it reads a few percent above the map instead"
      checked={S.rtxSkinFaceOn}
      onchange={(on) => rtxSet({ rtxSkinFaceOn: on })}
    />
  {/if}
  <Switch
    label="Solid glass"
    title="Glasses, bottles and liquids whose Iray material has Thin Walled off refract as closed solids, bending what is behind them, as Iray renders them. Off: all glass is a thin film that light passes straight through. Open or doubled meshes may look wrong as solids"
    checked={S.rtxSolidGlass}
    onchange={(on) => rtxSet({ rtxSolidGlass: on })}
  />
  <SelectField label="Max resolution" title="Largest frame the renderer streams; larger frames cost GPU time and frame rate" value={S.rtxMaxPixels} options={MAX_PIXELS} onchange={(v) => rtxSet({ rtxMaxPixels: +v })} />
</Section>

<Section title="Detail" id="render.detail">
  <SelectField
    label="Subdivision"
    title="Catmull-Clark subdivision of DAZ SubD meshes (figures and most clothing), as DAZ Studio applies it. Each level has four times the polygons of the one before"
    value={app.subdivision}
    options={SUBDIVISION}
    onchange={(v) => ((app.sceneSubdivision = null), loadSetting({ subdivision: +v }))}
  />
  <SelectField
    label="Max texture size"
    title="Largest texture loaded. DAZ skin maps are 4K or 8K; 8K keeps their pores at full detail and takes four times the texture memory, and 4096 keeps an 8K figure within a few GB of GPU memory. When GPU memory runs short, the largest textures are lowered to fit and a notice says so"
    value={S.maxTextureSize}
    options={TEXTURE_SIZES}
    onchange={(v) => loadSetting({ maxTextureSize: +v })}
  />
  <Switch
    label="Original textures"
    title="Load DAZ textures from their source images instead of the BC7-compressed cache. Full resolution and no compression artefacts, at about four times the texture memory or more; .tif and similar formats are still converted. Max texture size doesn't apply to them"
    checked={S.originalTextures}
    onchange={(on) => loadSetting({ originalTextures: on })}
  />
  <p class="hint">Applies to the next model you load.</p>
</Section>

{#if memory}
  <Section title="GPU memory" id="render.memory">
    <div class="memory-bar" class:over={memory.over} title="What the scene holds on the GPU. Past the budget nothing fails: what doesn't fit goes to system memory and frames get slower, and what gives way comes back by itself when there is room.">
      <span class="geometry" style:width="{memory.geometry * 100}%"></span>
      <span class="textures" style:width="{memory.textures * 100}%"></span>
      <span class="rest" style:width="{memory.rest * 100}%"></span>
    </div>
    <p class="memory-sum"><b>{memory.usedGb}</b> of {memory.budgetGb} GB <span class="key geometry">Geometry</span> <span class="key textures">Textures</span> <span class="key rest">Frame and driver</span></p>
    {#each memory.lines as line (line)}<p class="hint">{line}</p>{/each}
    {#if memory.next}<p class="hint">Next to give way: {memory.next}</p>{/if}
  </Section>
{/if}

<style>
  .memory-bar {
    display: flex;
    height: 8px;
    border-radius: 4px;
    overflow: hidden;
    background: var(--panel-2, rgba(127, 127, 127, 0.2));
    margin-bottom: 6px;
  }
  .memory-bar.over {
    outline: 1px solid var(--warn, #d9822b);
  }
  .memory-bar span {
    display: block;
    height: 100%;
  }
  .memory-sum {
    margin: 0 0 4px;
    font-size: 12px;
  }
  .memory-sum .key {
    margin-left: 8px;
    white-space: nowrap;
  }
  .memory-sum .key::before {
    content: '';
    display: inline-block;
    width: 8px;
    height: 8px;
    border-radius: 2px;
    margin-right: 4px;
    background: currentColor;
  }
  .memory-bar .geometry,
  .memory-sum .key.geometry {
    background: #5b8def;
    color: #5b8def;
  }
  .memory-bar .textures,
  .memory-sum .key.textures {
    background: #47b39d;
    color: #47b39d;
  }
  .memory-bar .rest,
  .memory-sum .key.rest {
    background: #8a8f98;
    color: #8a8f98;
  }
  .memory-sum .key.geometry,
  .memory-sum .key.textures,
  .memory-sum .key.rest {
    background: none;
  }
</style>
