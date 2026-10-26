<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import Slider from './Slider.svelte'
  import { chooseLibraryRoot } from '../lib/actions'
  import { textureCacheInfo, clearTextureCache, setTextureCacheCap, shaderCacheInfo, clearShaderCache, inTauri, type Settings } from '../lib/ipc'
  import { open, ask } from '@tauri-apps/plugin-dialog'

  const R = $derived(app.raster)
  const S = $derived(app.settings)
  const rtxOn = $derived((native.topics.render as { mode?: string } | undefined)?.mode === 'rtx')

  // compressed texture cache: size on disk (a listing of the folder), refreshed when the panel opens
  // and when the renderer's loads finish, not on every scene change (a gizmo drag is one per frame)
  let cacheInfo = $state<{ files: number; bytes: number; dir: string } | null>(null)
  const refreshCache = () => textureCacheInfo().then((i) => (cacheInfo = i), () => (cacheInfo = null))
  const working = $derived(!!native.runningJob)
  $effect(() => {
    if (!working) refreshCache()
  })
  async function clearCache() {
    await clearTextureCache()
    refreshCache()
  }
  const CACHE_GB = [5, 10, 20, 50, 100]
  // the folder is read when the app starts: until then the cache is where it was
  const cacheMovePending = $derived(!!cacheInfo && (S.textureCacheDir ? !cacheInfo.dir.startsWith(S.textureCacheDir) : cacheInfo.dir.includes('fv-texture-cache')))
  async function setCacheCap(gb: number) {
    app.updateSettings({ textureCacheGb: gb })
    await setTextureCacheCap(gb).catch((e) => app.notify(`Texture cache: ${(e as Error).message ?? e}`, 'error'))
    refreshCache()
  }
  /** Moves the cache to a folder of the user's choosing (null: back beside the library), from the next start. */
  async function moveCache(dir: string | null) {
    if (dir === (S.textureCacheDir ?? null)) return
    const where = dir ? `a folder in ${dir}` : 'beside the library'
    if (!(await ask(`The texture cache moves to ${where} the next time the app starts. What is cached now is cleared, and textures are compressed again as they load.`, { title: 'Move the texture cache', okLabel: 'Move' }))) return
    await clearTextureCache().catch(() => {})
    app.updateSettings({ textureCacheDir: dir })
    refreshCache()
  }
  async function pickCacheDir() {
    const picked = await open({ directory: true, title: 'Folder for the texture cache', defaultPath: S.textureCacheDir ?? undefined })
    if (typeof picked === 'string') await moveCache(picked)
  }
  // the renderer's shader cache: it writes there while it runs, so clearing restarts it
  let shaderCache = $state<{ files: number; bytes: number } | null>(null)
  let clearingShaders = $state(false)
  const refreshShaderCache = () => shaderCacheInfo().then((i) => (shaderCache = i), () => (shaderCache = null))
  refreshShaderCache()
  async function clearShaders() {
    clearingShaders = true
    const { width, height } = native.size
    try {
      await native.stop()
      await clearShaderCache()
    } catch (e) {
      app.notify(`Shader cache: ${(e as Error).message ?? e}`, 'error')
    } finally {
      await native.start(width || 1280, height || 720)
      clearingShaders = false
      refreshShaderCache()
    }
  }

  const gb = (b: number) => (b >= 1e9 ? `${(b / 1e9).toFixed(1)} GB` : `${Math.round(b / 1e6)} MB`)

  /** A setting the renderer loads with: it takes it for the next load. */
  function loadSetting(patch: Partial<Settings>) {
    app.updateSettings(patch)
    native.applySettings().catch((e) => app.notify(`Render settings: ${(e as Error).message ?? e}`, 'error'))
  }

  function rtxSet(patch: Partial<Settings>) {
    app.updateSettings(patch)
    native.rtx.applySettings()
    // the skin model changes materials: the renderer lowers them again
    if (patch.rtxSkinMode !== undefined && rtxOn) native.setMode('rtx').catch(() => {})
  }

  // choices rather than sliders: a long linear slider is too easy to drop to its minimum
  const REFINE_FRAMES = [64, 128, 256, 500, 1000, 2000, 4000]
  const DLSS_INPUT = [
    { value: 2, label: 'Full resolution' },
    { value: 1, label: 'Optimal (faster)' },
    { value: 0, label: 'Minimum (fastest)' },
  ]
  const DLSS_PRESET = [
    { value: 3, label: 'F (RR2, newest)' },
    { value: 2, label: 'E (transformer)' },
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
  <h3>Real-time</h3>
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
</div>

<div class="section">
    <h3>RTX</h3>
    <Slider label="Max bounces" value={S.rtxMaxBounces} min={1} max={20} step={1} digits={0} oninput={(v) => rtxSet({ rtxMaxBounces: v })} />
    <label class="field" title="Once the view stops, accumulate samples into a converged image: with the denoiser the renderer takes over from DLSS the next frame and blends the denoised image in as the samples come; otherwise it leaves DLSS half a second later"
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
      <!-- no samples-per-pixel control for the DLSS refine: the renderer traces one sample per pixel under
           Ray Reconstruction whatever it is asked, so the setting did nothing (the loop is compiled out of
           that shader variant); it comes back when the loop is a runtime branch -->
      {#if S.rtxRefineMode !== 'dlss'}
        <label class="field" title="Samples per pixel accumulated while refining, one a frame unless the adaptive sampler fits more into a frame">
          <span>Refine samples</span>
          <select value={String(S.rtxMaxFrames)} onchange={(e) => rtxSet({ rtxMaxFrames: +e.currentTarget.value })}>
            {#each REFINE_FRAMES as n (n)}<option value={String(n)}>{n}</option>{/each}
          </select>
          <span></span>
        </label>
        <label class="field" title="NVIDIA OptiX denoiser on the refined image, every other sample per pixel and at the end, taking over from DLSS the frame after the view stops"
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
    <label class="field" title="Measured: once the view is still, light random-walks under the skin as it does in measured human skin, coloured by the skin map, so pores soften and shadow edges, ears and fingers glow red (the moving view uses the surface model; the Material tab's Scatter distance tunes it). Volume: the same walk with the figure's own Iray scattering and absorption, much denser. Surface: the translucent share scattered at the surface, in both views">
      <span>Skin</span>
      <select value={S.rtxSkinMode} onchange={(e) => rtxSet({ rtxSkinMode: e.currentTarget.value as 'thin' | 'volume' | 'measured' })}>
        <option value="measured">Measured</option>
        <option value="volume">Volume (Iray)</option>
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
      <div class="row" title="Shaders compiled for your GPU and driver, kept so RTX starts without compiling them again. Clearing restarts the renderer, which rebuilds them; that takes a few seconds once.">
        <span class="muted small">Shader cache · {gb(shaderCache.bytes)} on disk</span>
        {#if shaderCache.files}<button onclick={clearShaders} disabled={clearingShaders} title="Restarts the renderer">Clear</button>{/if}
      </div>
    {/if}
    <p class="muted small">Applies live. While you orbit or edit, DLSS builds each frame from one sample per pixel; once the view is still, refining converges it.</p>
</div>

<div class="section">
  <h3>Geometry</h3>
  <label class="field" title="Catmull-Clark subdivision of DAZ SubD meshes (figures and most clothing), as DAZ Studio applies it">
    <span>Subdivision</span>
    <select value={String(S.subdivision)} onchange={(e) => loadSetting({ subdivision: +e.currentTarget.value })}>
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
  <label class="field" title="Largest texture loaded (on the next load). DAZ skin maps are 4K or 8K; 8K keeps their pores at full detail and takes four times the texture memory">
    <span>Max texture size</span>
    <select value={String(S.maxTextureSize)} onchange={(e) => loadSetting({ maxTextureSize: +e.currentTarget.value })}>
      <option value="1024">1024</option>
      <option value="2048">2048</option>
      <option value="4096">4096</option>
      <option value="8192">8192 (full)</option>
    </select>
    <span></span>
  </label>
  <label class="field" title="Load DAZ textures from their source images instead of the BC7-compressed cache (on the next load). Full resolution and no compression artefacts, at about four times the texture memory or more; .tif and similar formats are still converted">
    <span>Original textures</span>
    <input type="checkbox" checked={S.originalTextures} onchange={(e) => loadSetting({ originalTextures: e.currentTarget.checked })} />
    <span></span>
  </label>
  {#if cacheInfo}
    <div class="row" title="DAZ textures are decoded once, given mipmaps and BC7-compressed, and kept on disk for the renderer.">
      <span class="muted small">Texture cache · {cacheInfo.files} textures · {gb(cacheInfo.bytes)} on disk</span>
      {#if cacheInfo.files}<button onclick={clearCache}>Clear</button>{/if}
    </div>
    <label class="field" title="The least recently used textures are deleted when the cache grows past this">
      <span>Texture cache size</span>
      <select value={String(S.textureCacheGb)} onchange={(e) => setCacheCap(Number(e.currentTarget.value))}>
        {#each CACHE_GB as g (g)}<option value={String(g)}>{g} GB</option>{/each}
      </select>
      <span></span>
    </label>
    {#if inTauri}
      <div class="row" title={cacheInfo.dir}>
        <span class="muted small">{S.textureCacheDir ? `In ${S.textureCacheDir}` : 'Beside the library'}{cacheMovePending ? ' (from the next start)' : ''}</span>
        <button onclick={pickCacheDir}>Move…</button>
        {#if S.textureCacheDir}<button onclick={() => moveCache(null)}>Default</button>{/if}
      </div>
    {/if}
  {/if}
  <p class="muted small">Max texture size applies to the next model you load. 4096 keeps an 8K DAZ figure within a few GB of VRAM. Original textures skips the compressed cache, so it ignores Max texture size.</p>
</div>

<div class="section">
    <h3>DAZ content library</h3>
    <p class="path">{S.dazLibraryRoot ?? 'Not set'}</p>
    <div class="row">
      <button onclick={chooseLibraryRoot}>{S.dazLibraryRoot ? 'Change…' : 'Choose folder…'}</button>
      {#if S.dazLibraryRoot}<button onclick={() => app.openLibrary('daz')}>Browse</button>{/if}
    </div>
    <p class="muted small">Where .duf figures, clothing and their textures are found, besides the installed packages.</p>
    <label class="field"><span>Compress geometry on install</span><input type="checkbox" checked={S.compressInstalls} onchange={(e) => app.updateSettings({ compressInstalls: e.currentTarget.checked })} /><span></span></label>
    <p class="muted small">Plain-text .dsf and .duf files are gzipped as they are installed, at about a quarter of the size. DAZ Studio and this app read them either way. The Library's Packages list can compact what is already installed.</p>
</div>

<style>
  .small {
    font-size: 11px;
    line-height: 1.45;
  }

  .path {
    word-break: break-all;
    margin: 0 0 8px;
  }
</style>
