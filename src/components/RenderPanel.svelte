<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import { chooseLibraryRoot, applyTextureBudget, autoTextureBudget } from '../lib/actions'
  import { inTauri, textureCacheInfo, clearTextureCache, rtxShaderCacheInfo, clearRtxShaderCache, gpuMemory, type Settings } from '../lib/ipc'
  import { rtx } from '../lib/rtx/rtx.svelte'

  const R = $derived(app.raster)
  const S = $derived(app.settings)
  const V = $derived(app.settings.view)
  const RESOLUTIONS = [
    { value: 0, label: 'Device pixels (auto)' },
    { value: 0.5, label: '0.5× (fastest)' },
    { value: 0.75, label: '0.75×' },
    { value: 1, label: '1×' },
    { value: 1.5, label: '1.5×' },
    { value: 2, label: '2× (sharpest)' },
  ]

  function pt(patch: Partial<{ ptMaxBounces: number; ptTargetSamples: number; ptRenderScale: number; ptDenoise: boolean }>) {
    app.updateSettings(patch)
    app.viewer?.setPathTraceOptions({
      maxBounces: patch.ptMaxBounces,
      targetSamples: patch.ptTargetSamples,
      renderScale: patch.ptRenderScale,
      denoise: patch.ptDenoise,
    })
  }

  // compressed texture cache: size on disk, refreshed when the panel opens and after a load
  let cacheInfo = $state<{ files: number; bytes: number } | null>(null)
  const refreshCache = () => {
    if (inTauri) textureCacheInfo().then((i) => (cacheInfo = i), () => (cacheInfo = null))
  }
  $effect(() => {
    void app.model
    refreshCache()
  })
  async function clearCache() {
    await clearTextureCache()
    refreshCache()
  }
  // RTX shader cache: refreshed when the panel opens and when the renderer starts or stops (it
  // writes there while it runs); cleared only while it is stopped
  let shaderCache = $state<{ files: number; bytes: number } | null>(null)
  const refreshShaderCache = () => {
    if (inTauri) rtxShaderCacheInfo().then((i) => (shaderCache = i), () => (shaderCache = null))
  }
  $effect(() => {
    void rtx.running
    refreshShaderCache()
  })
  async function clearShaderCache() {
    try {
      await clearRtxShaderCache()
    } catch (e) {
      app.notify(`Shader cache: ${(e as Error).message ?? e}`, 'error')
    }
    refreshShaderCache()
  }
  // texture budget: Auto leaves 4 GB of the card for everything else
  let vram = $state<number | null>(null)
  if (inTauri) gpuMemory().then((v) => (vram = v))
  function setBudget(gb: number) {
    app.updateSettings({ textureBudget: gb })
    applyTextureBudget()
  }

  const gb = (b: number) => (b >= 1e9 ? `${(b / 1e9).toFixed(1)} GB` : `${Math.round(b / 1e6)} MB`)

  function rtxSet(patch: Partial<Settings>) {
    app.updateSettings(patch)
    rtx.applySettings(patch)
  }

  // choices rather than sliders: a long linear slider is too easy to drop to its minimum
  const REFINE_FRAMES = [64, 128, 256, 500, 1000, 2000, 4000]
  const STILL_SAMPLES = [2, 4, 8, 16]
  const DLSS_INPUT = [
    { value: 2, label: 'Full resolution' },
    { value: 1, label: 'Optimal (faster)' },
    { value: 0, label: 'Minimum (fastest)' },
  ]
  const DLSS_PRESET = [
    { value: 2, label: 'E (latest transformer)' },
    { value: 1, label: 'D (transformer)' },
    { value: 0, label: 'Default' },
  ]
  const SHADOW_SIZES = [
    { value: 1024, label: 'Low (1K)' },
    { value: 2048, label: 'Medium (2K)' },
    { value: 4096, label: 'High (4K)' },
    { value: 8192, label: 'Ultra (8K)' },
  ]
  const MAX_PIXELS = [
    { value: 1, label: '1 MP' },
    { value: 2.3, label: '2.3 MP (1080p)' },
    { value: 3.7, label: '3.7 MP (1440p)' },
    { value: 8.3, label: '8.3 MP (4K)' },
    { value: 0, label: 'Full (device pixels)' },
  ]
</script>

<div class="section">
  <h3>Viewport</h3>
  <label class="field" title="Real-time and path tracer resolution. Lower is faster, higher is sharper.">
    <span>Resolution</span>
    <select value={String(V.pixelRatio)} onchange={(e) => app.setView({ pixelRatio: +e.currentTarget.value })}>
      {#each RESOLUTIONS as r (r.value)}<option value={String(r.value)}>{r.label}</option>{/each}
    </select>
    <span></span>
  </label>
  <label class="field" title="Stop drawing about a second after the view stops changing. Saves GPU power and heat; nothing looks different."
    ><span>Idle when still</span><input type="checkbox" checked={V.idle} onchange={(e) => app.setView({ idle: e.currentTarget.checked })} /><span></span></label
  >
  <p class="muted small gpu" title={app.adapter}>{app.adapter || 'GPU initialising…'}</p>
</div>

<div class="section">
  <h3>Real-time</h3>
  {#if S.nativeViewport}
    <label class="field"><span>Shadows</span><input type="checkbox" checked={R.shadows} onchange={(e) => app.setRaster({ shadows: e.currentTarget.checked })} /><span></span></label>
    {#if R.shadows}
      <label class="field" title="The sun's shadow map. Larger is sharper and uses more GPU memory.">
        <span>Shadow quality</span>
        <select value={String(R.shadowSize)} onchange={(e) => app.setRaster({ shadowSize: +e.currentTarget.value })}>
          {#each SHADOW_SIZES as s (s.value)}<option value={String(s.value)}>{s.label}</option>{/each}
        </select>
        <span></span>
      </label>
      <label class="field" title="Shadows sharpen where they touch what casts them and soften with distance, as in the path tracer"
        ><span>Contact hardening</span><input type="checkbox" checked={R.contactHardening} onchange={(e) => app.setRaster({ contactHardening: e.currentTarget.checked })} /><span
        ></span></label
      >
    {/if}
    <label class="field" title="Under the figures, in Real-time and RTX: a floor, or only the shadows over the background">
      <span>Ground</span>
      <select value={R.ground} onchange={(e) => app.setRaster({ ground: e.currentTarget.value as typeof R.ground })}>
        <option value="floor">Floor</option>
        <option value="catcher">Shadow catcher</option>
        <option value="off">Off</option>
      </select>
      <span></span>
    </label>
  {:else}
    <label class="field"><span>Ambient occlusion</span><input type="checkbox" checked={R.ao} onchange={(e) => app.setRaster({ ao: e.currentTarget.checked })} /><span></span></label>
    {#if R.ao}
      <Slider label="AO radius" value={R.aoRadius} min={0.05} max={1.5} oninput={(v) => app.setRaster({ aoRadius: v })} />
      <Slider label="AO strength" value={R.aoIntensity} min={0} max={3} oninput={(v) => app.setRaster({ aoIntensity: v })} />
    {/if}
    <label class="field" title="Temporal anti-aliasing. Off uses 4× MSAA instead."
      ><span>Temporal AA</span><input type="checkbox" checked={R.taa} onchange={(e) => app.setRaster({ taa: e.currentTarget.checked })} /><span></span></label
    >
    <label class="field"><span>Shadows</span><input type="checkbox" checked={R.shadows} onchange={(e) => app.setRaster({ shadows: e.currentTarget.checked })} /><span></span></label>
    <label class="field"><span>Floor</span><input type="checkbox" checked={R.floor} onchange={(e) => app.setRaster({ floor: e.currentTarget.checked })} /><span></span></label>
  {/if}
</div>

<div class="section">
  <h3>Path tracer</h3>
  <Slider label="Target samples" value={S.ptTargetSamples} min={8} max={4096} step={8} digits={0} oninput={(v) => pt({ ptTargetSamples: v })} />
  <Slider label="Max bounces" value={S.ptMaxBounces} min={2} max={24} step={1} digits={0} oninput={(v) => pt({ ptMaxBounces: v })} />
  <Slider
    label="Render scale"
    title="Below 1, the tracer renders at lower resolution and FSR upscales the result"
    value={S.ptRenderScale}
    min={0.25}
    max={1}
    step={0.05}
    oninput={(v) => pt({ ptRenderScale: v })}
  />
  <label class="field" title="Open Image Denoise runs once the target sample count is reached"
    ><span>Denoise (OIDN)</span><input type="checkbox" checked={S.ptDenoise} onchange={(e) => pt({ ptDenoise: e.currentTarget.checked })} /><span></span></label
  >
  <p class="muted small">Accumulation restarts when the camera, lights or materials change. The denoiser runs once every pixel reaches the target.</p>
</div>

{#if inTauri}
  <div class="section">
    <h3>RTX renderer</h3>
    <Slider label="Max bounces" value={S.rtxMaxBounces} min={1} max={20} step={1} digits={0} oninput={(v) => rtxSet({ rtxMaxBounces: v })} />
    <label class="field" title="Half a second after the view stops, leave DLSS and accumulate samples into a converged image"
      ><span>Refine when still</span><input type="checkbox" checked={S.rtxRefine} onchange={(e) => rtxSet({ rtxRefine: e.currentTarget.checked })} /><span></span></label
    >
    {#if S.rtxRefine}
      <label class="field" title="Accumulate: add up samples into a converged image. DLSS: stay on Ray Reconstruction, which keeps its history while the view is still, with more samples per pixel">
        <span>Refine with</span>
        <select value={S.rtxRefineMode} onchange={(e) => rtxSet({ rtxRefineMode: e.currentTarget.value as 'accumulate' | 'dlss' })}>
          <option value="accumulate">Accumulation</option>
          <option value="dlss">DLSS, more samples</option>
        </select>
        <span></span>
      </label>
      {#if S.rtxRefineMode === 'dlss'}
        <label class="field" title="Samples per pixel each frame while the view is still; the frame rate drops with more">
          <span>Samples per pixel</span>
          <select value={String(S.rtxStillSamples)} onchange={(e) => rtxSet({ rtxStillSamples: +e.currentTarget.value })}>
            {#each STILL_SAMPLES as n (n)}<option value={String(n)}>{n}</option>{/each}
          </select>
          <span></span>
        </label>
      {:else}
        <label class="field" title="Frames accumulated while refining; each frame traces several samples per pixel">
          <span>Refine frames</span>
          <select value={String(S.rtxMaxFrames)} onchange={(e) => rtxSet({ rtxMaxFrames: +e.currentTarget.value })}>
            {#each REFINE_FRAMES as n (n)}<option value={String(n)}>{n}</option>{/each}
          </select>
          <span></span>
        </label>
        <label class="field" title="NVIDIA OptiX denoiser on the refined image, every frame"
          ><span>Denoise (OptiX)</span><input type="checkbox" checked={S.rtxDenoise} onchange={(e) => rtxSet({ rtxDenoise: e.currentTarget.checked })} /><span></span></label
        >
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
    <label class="field" title="Resolution DLSS Ray Reconstruction traces at while the view moves">
      <span>DLSS input</span>
      <select value={String(S.rtxDlssInput)} onchange={(e) => rtxSet({ rtxDlssInput: +e.currentTarget.value })}>
        {#each DLSS_INPUT as o (o.value)}<option value={String(o.value)}>{o.label}</option>{/each}
      </select>
      <span></span>
    </label>
    <label class="field" title="Ray Reconstruction network. The transformer presets resolve hair, pores and specular detail better than the default network">
      <span>DLSS preset</span>
      <select value={String(S.rtxDlssPreset)} onchange={(e) => rtxSet({ rtxDlssPreset: +e.currentTarget.value })}>
        {#each DLSS_PRESET as o (o.value)}<option value={String(o.value)}>{o.label}</option>{/each}
      </select>
      <span></span>
    </label>
    <label class="field" title="Volume: once the view is still, light random-walks under the skin with the figure's own Iray scattering and absorption, so cheeks, ears and lips carry its subsurface warmth (the moving view uses the surface model). Surface: the translucent share scattered at the surface, the look of the web path tracer, in both views">
      <span>Skin</span>
      <select value={S.rtxSkinMode} onchange={(e) => rtxSet({ rtxSkinMode: e.currentTarget.value as 'thin' | 'volume' })}>
        <option value="volume">Volume</option>
        <option value="thin">Surface</option>
      </select>
      <span></span>
    </label>
    <label class="field" title="Largest frame the renderer streams; larger frames cost GPU time and frame rate">
      <span>Max resolution</span>
      <select value={String(S.rtxMaxPixels)} onchange={(e) => rtxSet({ rtxMaxPixels: +e.currentTarget.value })}>
        {#each MAX_PIXELS as o (o.value)}<option value={String(o.value)}>{o.label}</option>{/each}
      </select>
      <span></span>
    </label>
    {#if shaderCache}
      <div class="row" title="Shaders compiled for your GPU and driver, kept so RTX starts without compiling them again. Clearing is safe: the next start rebuilds them, which takes a few seconds once.">
        <span class="muted small">Shader cache · {gb(shaderCache.bytes)} on disk</span>
        {#if shaderCache.files}<button onclick={clearShaderCache} disabled={rtx.running || !!rtx.busy} title={rtx.running || rtx.busy ? 'Stop RTX to clear its shader cache' : undefined}>Clear</button>{/if}
      </div>
    {/if}
    <p class="muted small">Applies live while RTX runs. While you orbit or edit, DLSS builds each frame from one sample per pixel; once the view is still, refining converges it like the path tracer.</p>
  </div>
{/if}

<div class="section">
  <h3>Geometry</h3>
  <label class="field" title="Catmull-Clark subdivision of DAZ SubD meshes (figures and most clothing), as DAZ Studio applies it">
    <span>Subdivision</span>
    <select value={String(S.subdivision)} onchange={(e) => app.updateSettings({ subdivision: +e.currentTarget.value })}>
      <option value="0">Off (base mesh)</option>
      <option value="1">Level 1</option>
      <option value="2">Level 2 (as DAZ renders)</option>
    </select>
    <span></span>
  </label>
  <p class="muted small">Smooths DAZ figures and clothing the way DAZ Studio does. Applies to the next model you load. Each level has four times the polygons of the one before.</p>
</div>

<div class="section">
  <h3>Textures</h3>
  <label class="field" title="Largest texture loaded, and the largest the RTX renderer gets (on the next load or Reload RTX). DAZ skin maps are 4K or 8K; 8K keeps their pores at full detail and takes four times the texture memory">
    <span>Max texture size</span>
    <select value={String(S.maxTextureSize)} onchange={(e) => app.updateSettings({ maxTextureSize: +e.currentTarget.value })}>
      <option value="1024">1024</option>
      <option value="2048">2048</option>
      <option value="4096">4096</option>
      <option value="8192">8192 (full)</option>
    </select>
    <span></span>
  </label>
  {#if inTauri}
    <label class="field" title="DAZ textures are decoded once, given mipmaps and BC7-compressed, and kept on disk. Later loads skip decoding, and textures take a quarter of the GPU memory."
      ><span>Compressed texture cache</span><input type="checkbox" checked={S.textureCache} onchange={(e) => app.updateSettings({ textureCache: e.currentTarget.checked })} /><span></span></label
    >
    {#if cacheInfo}
      <div class="row">
        <span class="muted small">{cacheInfo.files} textures · {gb(cacheInfo.bytes)} on disk</span>
        {#if cacheInfo.files}<button onclick={clearCache}>Clear</button>{/if}
      </div>
    {/if}
    {#if S.textureCache}
      <label class="field" title="GPU memory for cached textures, shared by every loaded model and by the path tracer's and RTX renderer's copies. Within it, each texture is raised to the detail its size on screen needs; over it, the least visible ones give detail back first.">
        <span>Texture memory</span>
        <select value={String(S.textureBudget)} onchange={(e) => setBudget(+e.currentTarget.value)}>
          <option value="0">Auto{vram ? ` (${gb(autoTextureBudget(vram))})` : ''}</option>
          {#each [1, 2, 4, 6, 8, 12] as v (v)}<option value={String(v)}>{v} GB</option>{/each}
        </select>
        <span></span>
      </label>
    {/if}
  {/if}
  <p class="muted small">Max texture size applies to the next model you load. 4096 keeps an 8K DAZ figure within a few GB of VRAM; the texture cache cuts that to a quarter and fits textures to the texture memory.</p>
</div>

{#if inTauri}
  <div class="section">
    <h3>DAZ content library</h3>
    <p class="path">{S.dazLibraryRoot ?? 'Not set'}</p>
    <div class="row">
      <button onclick={chooseLibraryRoot}>{S.dazLibraryRoot ? 'Change…' : 'Choose folder…'}</button>
      {#if S.dazLibraryRoot}<button onclick={() => app.openLibrary('daz')}>Browse</button>{/if}
    </div>
    <p class="muted small">Used to find textures for DAZ FBX exports and to open .duf figures directly.</p>
  </div>
{/if}

<style>
  .gpu {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    margin: 4px 0 0;
  }

  .small {
    font-size: 11px;
    line-height: 1.45;
  }

  .path {
    word-break: break-all;
    margin: 0 0 8px;
  }
</style>
