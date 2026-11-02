<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import Slider from './Slider.svelte'
  import { chooseLibraryRoot } from '../lib/actions'
  import { textureCacheInfo, clearTextureCache, setTextureCacheCap, shaderCacheInfo, clearShaderCache, inTauri, type Settings } from '../lib/ipc'
  import { open, ask } from '@tauri-apps/plugin-dialog'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'
  import { gpuMemoryBar } from '../lib/native/quality'

  const R = $derived(app.raster)
  const S = $derived(app.settings)
  const memory = $derived(gpuMemoryBar(native.topics))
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
    // a file the renderer still has open can't be deleted on Windows: say what was left
    await clearTextureCache().catch((e) => app.notify(`Texture cache: ${(e as Error).message ?? e}`, 'warn', 8000))
    refreshCache()
  }
  const CACHE_GB = [5, 10, 20, 50, 100].map((g) => ({ value: g, label: `${g} GB` }))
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
    // it restarts the renderer, which closes the scene: what isn't saved is offered back from its crash copy
    const unsaved = native.unsaved ? ' The scene has changes that were not saved; the renderer offers them back when it starts.' : ''
    if (native.props.length && !(await ask(`Clearing the shader cache restarts the renderer, which closes the scene.${unsaved}`, { title: 'Clear the shader cache', kind: 'warning', okLabel: 'Clear and restart' }))) return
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
  const REFINE_FRAMES = [64, 128, 256, 500, 1000, 2000, 4000].map((n) => ({ value: n, label: String(n) }))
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
  const SHADOW_SIZES = [
    { value: 1024, label: 'Low (1K)' },
    { value: 2048, label: 'Medium (2K)' },
    { value: 4096, label: 'High (4K)' },
    { value: 8192, label: 'Ultra (8K)' },
  ]
  const GROUND = [
    { value: 'floor', label: 'Floor' },
    { value: 'catcher', label: 'Shadow catcher' },
    { value: 'off', label: 'Off' },
  ]
  const REFINE_WITH = [
    { value: 'accumulate', label: 'Accumulation' },
    { value: 'dlss', label: 'DLSS, more samples' },
  ]
  const MOVING_BOUNCES = [
    { value: 0, label: 'Same as Max bounces' },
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

<Section title="Real-time" id="render.raster">
  <Switch label="Shadows" checked={R.shadows} onchange={(on) => app.setRaster({ shadows: on })} />
  {#if R.shadows}
    <SelectField label="Shadow quality" title="The sun's shadow map. Larger is sharper and uses more GPU memory." value={R.shadowSize} options={SHADOW_SIZES} onchange={(v) => app.setRaster({ shadowSize: +v })} />
    <Switch label="Contact hardening" title="Shadows sharpen where they touch what casts them and soften with distance, as in the path tracer" checked={R.contactHardening} onchange={(on) => app.setRaster({ contactHardening: on })} />
  {/if}
  <SelectField label="Ground" title="Under the figures, in Real-time and RTX: a floor, or only the shadows over the background" value={R.ground} options={GROUND} onchange={(v) => app.setRaster({ ground: v as typeof R.ground })} />
</Section>

<Section title="RTX" id="render.rtx" tip="Applies live. While you orbit or edit, DLSS builds each frame from one sample per pixel; once the view is still, refining converges it.">
  <Slider label="Max bounces" value={S.rtxMaxBounces} min={1} max={20} step={1} digits={0} oninput={(v) => rtxSet({ rtxMaxBounces: v })} />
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
    title="Hair while the view moves. Fast ends each path at its third hair fibre and stands in for the rest of the lock's light: about 5 ms a frame faster on a full head of hair, a little flatter. Full traces on through the lock. The still always traces the full hair"
    value={S.rtxMovingHair}
    options={MOVING_HAIR}
    onchange={(v) => rtxSet({ rtxMovingHair: v as 'fast' | 'full' })}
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
    <!-- no samples-per-pixel control for the DLSS refine: the renderer traces one sample per pixel under
         Ray Reconstruction whatever it is asked, so the setting did nothing (the loop is compiled out of
         that shader variant); it comes back when the loop is a runtime branch -->
    {#if S.rtxRefineMode !== 'dlss'}
      <SelectField label="Refine samples" title="Samples per pixel accumulated while refining, one a frame unless the adaptive sampler fits more into a frame" value={S.rtxMaxFrames} options={REFINE_FRAMES} onchange={(v) => rtxSet({ rtxMaxFrames: +v })} />
      <SelectField
        label="Still quality"
        title="When a pixel of the still stops sampling. Balanced: after at least 128 samples, once its noise is small for its brightness; at 256 refine samples about 40% sooner than Exact on a lit portrait and 15% in a dim room lit by small lamps, with the skin's pores kept. Fast: after at least 64, sooner again (about 60% and 25%), but the denoiser then smooths away fine detail such as pores, and a dim room's shadows can come out a little patchy. Exact: every pixel takes every sample"
        value={S.rtxStillQuality}
        options={STILL_QUALITY}
        onchange={(v) => rtxSet({ rtxStillQuality: v as 'fast' | 'balanced' | 'exact' })}
      />
      <Switch label="Denoise (OptiX)" title="NVIDIA OptiX denoiser on the refined image, every other sample per pixel and at the end, taking over from DLSS the frame after the view stops" checked={S.rtxDenoise} onchange={(on) => rtxSet({ rtxDenoise: on })} />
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
  <SelectField label="Max resolution" title="Largest frame the renderer streams; larger frames cost GPU time and frame rate" value={S.rtxMaxPixels} options={MAX_PIXELS} onchange={(v) => rtxSet({ rtxMaxPixels: +v })} />
  {#if shaderCache}
    <div class="cache" title="Shaders compiled for your GPU and driver, kept so RTX starts without compiling them again. Clearing also empties the graphics driver's own shader cache, which stops keeping new shaders once full, and restarts the renderer, which rebuilds them; that takes a few seconds once.">
      <span>Shader cache <b>{gb(shaderCache.bytes)}</b></span>
      {#if shaderCache.files}<button class="ghost" onclick={clearShaders} disabled={clearingShaders} title="Restarts the renderer">{clearingShaders ? 'Clearing…' : 'Clear'}</button>{/if}
    </div>
  {/if}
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

<Section title="Geometry" id="render.geometry">
  <SelectField label="Subdivision" title="Catmull-Clark subdivision of DAZ SubD meshes (figures and most clothing), as DAZ Studio applies it" value={app.subdivision} options={SUBDIVISION} onchange={(v) => ((app.sceneSubdivision = null), loadSetting({ subdivision: +v }))} />
  <p class="hint">Smooths DAZ figures and clothing the way DAZ Studio does, on the next model you load. Each level has four times the polygons of the one before.</p>
</Section>

<Section title="Textures" id="render.textures">
  <SelectField
    label="Max texture size"
    title="Largest texture loaded (on the next load). DAZ skin maps are 4K or 8K; 8K keeps their pores at full detail and takes four times the texture memory"
    value={S.maxTextureSize}
    options={TEXTURE_SIZES}
    onchange={(v) => loadSetting({ maxTextureSize: +v })}
  />
  <Switch
    label="Original textures"
    title="Load DAZ textures from their source images instead of the BC7-compressed cache (on the next load). Full resolution and no compression artefacts, at about four times the texture memory or more; .tif and similar formats are still converted"
    checked={S.originalTextures}
    onchange={(on) => loadSetting({ originalTextures: on })}
  />
  {#if cacheInfo}
    <div class="cache" title="DAZ textures are decoded once, given mipmaps and BC7-compressed, and kept on disk for the renderer.">
      <span>Texture cache <b>{cacheInfo.files} textures · {gb(cacheInfo.bytes)}</b></span>
      {#if cacheInfo.files}<button class="ghost" onclick={clearCache}>Clear</button>{/if}
    </div>
    <SelectField label="Cache size" title="The least recently used textures are deleted when the cache grows past this" value={S.textureCacheGb} options={CACHE_GB} onchange={(v) => setCacheCap(Number(v))} />
    {#if inTauri}
      <div class="cache" title={cacheInfo.dir}>
        <span class="where">{S.textureCacheDir ? `In ${S.textureCacheDir}` : 'Beside the library'}{cacheMovePending ? ' (from the next start)' : ''}</span>
        <button class="ghost" onclick={pickCacheDir}>Move…</button>
        {#if S.textureCacheDir}<button class="ghost" onclick={() => moveCache(null)}>Default</button>{/if}
      </div>
    {/if}
  {/if}
  <p class="hint">Max texture size applies to the next model you load. 4096 keeps an 8K DAZ figure within a few GB of VRAM. When GPU memory runs short, the largest textures are lowered to fit and a notice says so. Original textures skips the compressed cache, so neither applies to it.</p>
</Section>

<Section title="DAZ content library" id="render.library">
  <div class="library">
    <span class="path" class:muted={!S.dazLibraryRoot} title={S.dazLibraryRoot ?? undefined}>{S.dazLibraryRoot ?? 'Not set'}</span>
    <button onclick={chooseLibraryRoot}><Icon name="folder" size={14} />{S.dazLibraryRoot ? 'Change…' : 'Choose…'}</button>
    {#if S.dazLibraryRoot}<button onclick={() => app.openLibrary('daz')}>Browse</button>{/if}
  </div>
  <p class="hint">Where .duf figures, clothing and their textures are found, besides the installed packages.</p>
  <Switch label="Iray materials for 3Delight items" checked={S.autoIrayPresets} onchange={(on) => app.updateSettings({ autoIrayPresets: on })} />
  <p class="hint">An older item worn from the Library takes its installed Iray material preset when one keeps its look (the same textures). The Clothes tab's colours put it back as worn.</p>
  <Switch label="Compress geometry on install" checked={S.compressInstalls} onchange={(on) => app.updateSettings({ compressInstalls: on })} />
  <p class="hint">Plain-text .dsf and .duf files are gzipped as they are installed, at about a quarter of the size. DAZ Studio and this app read them either way. The Library's Packages list can compact what is already installed.</p>
</Section>

<style>
  .cache {
    display: flex;
    align-items: center;
    gap: 6px;
    min-height: 28px;
    color: var(--muted);
  }

  .cache > span {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .cache b {
    margin-left: 4px;
    font-weight: 500;
    color: var(--text);
  }

  .cache button {
    min-height: 22px;
    font-size: 12px;
  }

  .where {
    font-size: 12px;
  }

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
  .library {
    display: flex;
    align-items: center;
    gap: 6px;
  }

  .path {
    flex: 1;
    min-width: 0;
    padding: 4px 8px;
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    font-size: 12px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
