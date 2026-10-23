<script lang="ts">
  // Export: an image at any resolution from the current renderer, or the model as GLB.
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import { rtx } from '../lib/rtx/rtx.svelte'
  import { inTauri, type ExportImageSettings } from '../lib/ipc'
  import { saveBlob, saveRtxImage, exportModel, exportBaseName, timestamp, exportNativeImage } from '../lib/actions'

  type Tab = 'image' | 'model'
  let tab = $state<Tab>('image')

  const PRESETS = [
    { label: 'Viewport size', w: 0, h: 0 },
    { label: 'HD 1280 × 720', w: 1280, h: 720 },
    { label: 'Full HD 1920 × 1080', w: 1920, h: 1080 },
    { label: 'QHD 2560 × 1440', w: 2560, h: 1440 },
    { label: '4K 3840 × 2160', w: 3840, h: 2160 },
    { label: 'Square 2048 × 2048', w: 2048, h: 2048 },
    { label: 'Portrait 4:5 1080 × 1350', w: 1080, h: 1350 },
    { label: 'Story 9:16 1080 × 1920', w: 1080, h: 1920 },
    { label: 'Poster 2:3 3000 × 4500', w: 3000, h: 4500 },
  ]
  const FORMATS = [
    { id: 'png', label: 'PNG (lossless)', mime: 'image/png', ext: 'png' },
    { id: 'jpeg', label: 'JPEG', mime: 'image/jpeg', ext: 'jpg' },
    { id: 'webp', label: 'WebP', mime: 'image/webp', ext: 'webp' },
  ] as const

  const viewportSize = () => {
    const c = app.viewer?.canvas
    return { w: c?.width ?? 1920, h: c?.height ?? 1080 }
  }

  const saved = app.settings.exportImage
  let width = $state(saved.width || viewportSize().w)
  let height = $state(saved.height || viewportSize().h)
  let useViewport = $state(saved.width === 0)
  let format = $state<ExportImageSettings['format']>(saved.format)
  let quality = $state(saved.quality)
  let lockAspect = $state(true)

  let running = $state(false)
  let progress = $state(0)
  let label = $state('')
  let controller: AbortController | null = null

  const maxSize = $derived(app.viewer?.maxImageSize ?? 8192)
  const size = $derived(useViewport ? viewportSize() : { w: width, h: height })
  const megapixels = $derived((size.w * size.h) / 1e6)
  const preset = $derived(useViewport ? 'Viewport size' : (PRESETS.find((p) => p.w === width && p.h === height)?.label ?? 'Custom'))
  const tooBig = $derived(size.w > maxSize || size.h > maxSize)
  const formats = $derived(app.settings.nativeViewport ? FORMATS.filter((f) => f.id !== 'webp') : FORMATS)
  const fmt = $derived(FORMATS.find((f) => f.id === format)!)
  const how = $derived(
    app.settings.nativeViewport
      ? 'The renderer saves its frame at this size, in the mode it is in (a path-traced still is left to refine first).'
      : app.mode === 'pathtrace'
      ? `Path traced to ${app.settings.ptTargetSamples} samples${app.settings.ptDenoise ? ', then denoised' : ''}. Large images take longer: the time grows with the pixel count.`
      : 'Real-time renderer, with temporal anti-aliasing settled over 48 frames.',
  )

  function pickPreset(name: string) {
    const p = PRESETS.find((x) => x.label === name)
    if (!p) return
    useViewport = p.w === 0
    if (!useViewport) {
      width = p.w
      height = p.h
    }
  }

  function setWidth(v: number) {
    if (!Number.isFinite(v) || v <= 0) return
    if (lockAspect && width > 0) height = Math.round((v * height) / width)
    width = Math.round(v)
    useViewport = false
  }

  function setHeight(v: number) {
    if (!Number.isFinite(v) || v <= 0) return
    if (lockAspect && height > 0) width = Math.round((v * width) / height)
    height = Math.round(v)
    useViewport = false
  }

  function close() {
    if (running) return
    app.exportOpen = false
  }

  // the renderer saves PNG or JPEG itself, at the frame's size
  async function renderNativeImage() {
    if (running) return
    const { w, h } = size
    app.updateSettings({ exportImage: { width: useViewport ? 0 : width, height: useViewport ? 0 : height, format: format === 'webp' ? 'png' : format, quality } })
    running = true
    progress = 0
    label = 'Starting'
    try {
      const file = await exportNativeImage({ width: w, height: h, format: format === 'jpeg' ? 'jpeg' : 'png' }, (l) => (label = l))
      if (file) {
        app.notify(`Saved ${file} (${w} × ${h})`)
        app.exportOpen = false
      }
    } catch (e) {
      app.notify(`Image export failed: ${(e as Error).message ?? e}`, 'error', 10000)
    } finally {
      running = false
    }
  }

  async function renderImage() {
    if (app.settings.nativeViewport) return renderNativeImage()
    const viewer = app.viewer
    if (!viewer || running) return
    app.updateSettings({ exportImage: { width: useViewport ? 0 : width, height: useViewport ? 0 : height, format, quality } })
    running = true
    progress = 0
    label = 'Starting'
    controller = new AbortController()
    const { w, h } = size
    try {
      const blob = await viewer.renderImage({
        width: w,
        height: h,
        type: fmt.mime,
        quality,
        signal: controller.signal,
        onProgress: (f, l) => {
          progress = f
          label = l
        },
      })
      running = false
      const name = `${exportBaseName()}-${w}x${h}-${timestamp()}.${fmt.ext}`
      const file = await saveBlob(blob, name, { name: fmt.label, extensions: [fmt.ext] }, 'Save image')
      if (file) {
        app.notify(`Saved ${file} (${w} × ${h})`)
        app.exportOpen = false
      }
    } catch (e) {
      if ((e as Error).name !== 'AbortError') app.notify(`Image export failed: ${(e as Error).message ?? e}`, 'error', 10000)
    } finally {
      running = false
      controller = null
    }
  }

  async function saveRtx() {
    app.exportOpen = false
    await saveRtxImage()
  }

  async function saveModel() {
    app.exportOpen = false
    await exportModel()
  }

  function onKey(e: KeyboardEvent) {
    if (e.key === 'Escape') {
      if (running) controller?.abort()
      else close()
    }
  }
</script>

<svelte:window onkeydown={onKey} />

<div class="backdrop" role="presentation" onclick={(e) => e.target === e.currentTarget && close()}>
  <div class="panel" role="dialog" aria-modal="true" aria-label="Export">
    <header class="row">
      <h2>Export</h2>
      <div class="tabs" role="tablist">
        <button role="tab" aria-selected={tab === 'image'} class:on={tab === 'image'} onclick={() => (tab = 'image')} disabled={running}>Image</button>
        <button role="tab" aria-selected={tab === 'model'} class:on={tab === 'model'} onclick={() => (tab = 'model')} disabled={running}>Model</button>
      </div>
      <div class="grow"></div>
      <button class="ghost" onclick={close} disabled={running} aria-label="Close">✕</button>
    </header>

    {#if tab === 'image'}
      <div class="body">
        {#if rtx.running}
          <p>The RTX renderer is showing. Its frame is saved at the size it renders ({rtx.stats ? `${rtx.stats.width} × ${rtx.stats.height}` : 'the viewport size'}), with refining and denoising as set in the Render tab.</p>
          <p class="muted small">To render at another size, exit RTX and export from the real-time view or the path tracer.</p>
          <div class="actions">
            <button onclick={close}>Cancel</button>
            <button class="primary" onclick={saveRtx} disabled={!inTauri}>Save RTX frame…</button>
          </div>
        {:else}
          <label class="field">
            <span>Size</span>
            <select value={preset} onchange={(e) => pickPreset(e.currentTarget.value)} disabled={running}>
              {#each PRESETS as p (p.label)}<option value={p.label}>{p.label}</option>{/each}
              {#if preset === 'Custom'}<option value="Custom">Custom</option>{/if}
            </select>
            <span></span>
          </label>
          <div class="field">
            <span>Width × height</span>
            <div class="row dims">
              <input type="number" min="16" max={maxSize} value={size.w} onchange={(e) => setWidth(+e.currentTarget.value)} disabled={running} aria-label="Width" />
              <span class="muted">×</span>
              <input type="number" min="16" max={maxSize} value={size.h} onchange={(e) => setHeight(+e.currentTarget.value)} disabled={running} aria-label="Height" />
            </div>
            <label class="lock" title="Keep the aspect ratio when editing one side"><input type="checkbox" bind:checked={lockAspect} disabled={running} /> Lock</label>
          </div>
          <label class="field">
            <span>Format</span>
            <select bind:value={format} disabled={running}>
              {#each formats as f (f.id)}<option value={f.id}>{f.label}</option>{/each}
            </select>
            <span></span>
          </label>
          {#if format !== 'png'}
            <Slider label="Quality" value={Math.round(quality * 100)} min={50} max={100} step={1} digits={0} disabled={running} oninput={(v) => (quality = v / 100)} />
          {/if}

          <p class="muted small">{how} The framing follows the image's aspect ratio around the current camera; the grid and selection box are left out. {megapixels.toFixed(1)} MP.</p>
          {#if tooBig}<p class="warn small">This GPU renders at most {maxSize} pixels per side; the image will be clamped.</p>{/if}

          {#if running}
            <div class="progress">
              <div class="bar"><div style:width="{Math.round(progress * 100)}%"></div></div>
              <span class="muted small">{label}</span>
            </div>
          {/if}

          <div class="actions">
            {#if running}
              <button onclick={() => controller?.abort()}>Cancel render</button>
            {:else}
              <button onclick={close}>Cancel</button>
              <button class="primary" onclick={renderImage} disabled={!app.viewer || app.building}>Render and save…</button>
            {/if}
          </div>
        {/if}
      </div>
    {:else}
      <div class="body">
        {#if app.model}
          {@const s = app.model.stats}
          <p>Saves <b>{app.model.name}</b> as a binary glTF (.glb) as it looks now: current pose, morphs and material settings, with its skeleton, skin weights and animation clips, so it can be posed further in Blender or another tool.</p>
          <p class="muted small">{s.meshes} meshes · {s.triangles.toLocaleString()} triangles · {s.materials} materials · {s.textures} textures · {s.bones} bones. Textures are embedded at up to {app.settings.maxTextureSize} px (Render tab › Max texture size). Hidden objects and toon outline shells are left out.</p>
          <div class="actions">
            <button onclick={close}>Cancel</button>
            <button class="primary" onclick={saveModel} disabled={!!app.busy}>Export GLB…</button>
          </div>
        {:else}
          <p class="muted">Load a model first.</p>
        {/if}
      </div>
    {/if}
  </div>
</div>

<style>
  .backdrop {
    position: fixed;
    inset: 0;
    background: rgb(0 0 0 / 0.45);
    display: grid;
    place-items: center;
    z-index: 40;
  }

  .panel {
    width: min(520px, 94vw);
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: 10px;
    overflow: hidden;
    box-shadow: 0 20px 60px rgb(0 0 0 / 0.5);
  }

  header {
    padding: 10px 14px;
    border-bottom: 1px solid var(--line);
  }

  h2 {
    font-size: 15px;
    margin: 0 8px 0 0;
  }

  .grow {
    flex: 1;
  }

  .tabs {
    display: flex;
    gap: 2px;
  }

  .tabs button {
    background: transparent;
    border-color: transparent;
    color: var(--muted);
  }

  .tabs button.on {
    color: var(--text);
    background: var(--panel-2);
    border-color: var(--line);
  }

  .body {
    padding: 12px 16px 16px;
    display: grid;
    gap: 4px;
  }

  .body p {
    margin: 4px 0;
    line-height: 1.5;
  }

  .small {
    font-size: 11.5px;
  }

  .warn {
    color: var(--warn);
  }

  .dims input {
    width: 0;
    flex: 1;
  }

  .lock {
    display: flex;
    align-items: center;
    gap: 4px;
    font-size: 11px;
    color: var(--muted);
  }

  .progress {
    display: grid;
    gap: 6px;
    margin-top: 6px;
  }

  .bar {
    height: 4px;
    background: var(--line);
    border-radius: 2px;
    overflow: hidden;
  }

  .bar div {
    height: 100%;
    background: var(--accent);
    transition: width 0.2s;
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    gap: 8px;
    margin-top: 10px;
  }
</style>
