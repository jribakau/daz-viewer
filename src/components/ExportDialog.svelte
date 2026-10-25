<script lang="ts">
  // Export: an image at any resolution from the renderer, in the mode it is in, or the model as GLB.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import type { ExportImageSettings } from '../lib/ipc'
  import { exportModel, exportNativeImage } from '../lib/actions'
  import { trapFocus } from '../lib/trapFocus'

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
  // the renderer writes PNG and JPEG itself
  const FORMATS = [
    { id: 'png', label: 'PNG (lossless)' },
    { id: 'jpeg', label: 'JPEG' },
  ] as const
  /** The largest side the renderer's frame takes. */
  const MAX_SIZE = 8192

  const viewportSize = () => ({ w: native.size.width || 1920, h: native.size.height || 1080 })

  const saved = app.settings.exportImage
  let width = $state(saved.width || viewportSize().w)
  let height = $state(saved.height || viewportSize().h)
  let useViewport = $state(saved.width === 0)
  let format = $state<ExportImageSettings['format']>(saved.format === 'jpeg' ? 'jpeg' : 'png')
  const quality = saved.quality
  let lockAspect = $state(true)

  let running = $state(false)
  /** Cancels a render under way: the Cancel button, Escape. */
  let abort: AbortController | null = null
  // the mode the image is rendered in is the one the renderer is in
  const rtx = $derived((native.topics.render as { mode?: string } | undefined)?.mode === 'rtx')
  let label = $state('')

  const size = $derived(useViewport ? viewportSize() : { w: width, h: height })
  /** GPU memory as the renderer sees it (`render.budget`): the driver's budget, what is in use, and what a pixel of the frame costs in its mode. Null for a renderer without it. */
  type Budget = { known: boolean; budgetBytes: number; usageBytes: number; bytesPerPixel: number; width: number; height: number }
  let budget = $state<Budget | null>(null)
  native.cmd<Budget>('render.budget').then((b) => (budget = b.known ? b : null), () => (budget = null))
  // what the size asks for over the frame drawn now; the renderer refuses a size over nine tenths of what is free
  const memory = $derived.by(() => {
    if (!budget) return null
    const more = (size.w * size.h - budget.width * budget.height) * budget.bytesPerPixel
    const free = budget.budgetBytes - budget.usageBytes
    return { needGB: Math.max(0, more) / 1e9, freeGB: Math.max(0, free) / 1e9, over: more > free * 0.9 }
  })
  const megapixels = $derived((size.w * size.h) / 1e6)
  const preset = $derived(useViewport ? 'Viewport size' : (PRESETS.find((p) => p.w === width && p.h === height)?.label ?? 'Custom'))
  const tooBig = $derived(size.w > MAX_SIZE || size.h > MAX_SIZE)
  // the figure or model exported: the selected one, or the only one
  const scene = $derived(native.activeProp)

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
    if (running) {
      abort?.abort()
      return
    }
    app.exportOpen = false
  }

  async function renderImage() {
    if (running) return
    const w = Math.min(MAX_SIZE, size.w)
    const h = Math.min(MAX_SIZE, size.h)
    app.updateSettings({ exportImage: { width: useViewport ? 0 : width, height: useViewport ? 0 : height, format, quality } })
    running = true
    label = 'Starting'
    abort = new AbortController()
    const signal = abort.signal
    try {
      const saved = await exportNativeImage({ width: w, height: h, format: format === 'jpeg' ? 'jpeg' : 'png', signal }, (l) => (label = l))
      if (signal.aborted) app.notify('Image export cancelled')
      if (saved) {
        if (saved.converged) app.notify(`Saved ${saved.path} (${w} × ${h})`)
        else app.notify(`Saved ${saved.path} (${w} × ${h}) before the image finished refining`, 'error', 10000)
        app.exportOpen = false
      }
    } catch (e) {
      app.notify(`Image export failed: ${(e as Error).message ?? e}`, 'error', 10000)
    } finally {
      running = false
      abort = null
    }
  }

  async function saveModel() {
    app.exportOpen = false
    await exportModel({ prop: scene?.id })
  }

  async function saveScene() {
    app.exportOpen = false
    await exportModel({ scene: true })
  }

  function onKey(e: KeyboardEvent) {
    if (e.key === 'Escape') close()
  }
</script>

<svelte:window onkeydown={onKey} />

<div class="backdrop" role="presentation" onclick={(e) => e.target === e.currentTarget && close()}>
  <div class="panel" role="dialog" aria-modal="true" aria-label="Export" tabindex="-1" use:trapFocus={{ initial: 'button.primary' }}>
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
              <input type="number" min="16" max={MAX_SIZE} value={size.w} onchange={(e) => setWidth(+e.currentTarget.value)} disabled={running} aria-label="Width" />
              <span class="muted">×</span>
              <input type="number" min="16" max={MAX_SIZE} value={size.h} onchange={(e) => setHeight(+e.currentTarget.value)} disabled={running} aria-label="Height" />
            </div>
            <label class="lock" title="Keep the aspect ratio when editing one side"><input type="checkbox" bind:checked={lockAspect} disabled={running} /> Lock</label>
          </div>
          <label class="field">
            <span>Format</span>
            <select bind:value={format} disabled={running}>
              {#each FORMATS as f (f.id)}<option value={f.id}>{f.label}</option>{/each}
            </select>
            <span></span>
          </label>

          <p class="muted small">
            Rendered in <b>{rtx ? 'RTX' : 'Real-time'}</b>, the mode the viewport is in{rtx ? ': the still is left to refine first' : '; switch to RTX first for a path-traced image'}. The framing
            follows the image's aspect ratio around the current camera. {megapixels.toFixed(1)} MP.
          </p>
          {#if tooBig}<p class="warn small">The renderer takes at most {MAX_SIZE} pixels per side; the image will be clamped.</p>{/if}
          {#if memory?.over}<p class="warn small">This size needs about {memory.needGB.toFixed(1)} GB more of GPU memory and {memory.freeGB.toFixed(1)} GB is free: the renderer will refuse it. Free memory (a smaller viewport, fewer figures) or pick a smaller size.</p>{/if}

          {#if running}
            <div class="progress">
              <span class="muted small">{label}…</span>
            </div>
          {/if}

          <div class="actions">
            <button onclick={close} title={running ? 'Stop the render; nothing is saved' : undefined}>Cancel</button>
            <button class="primary" onclick={renderImage} disabled={!native.base || running}>Render and save…</button>
          </div>
      </div>
    {:else}
      <div class="body">
        {#if scene && (scene.kind === 'figure' || scene.kind === 'model')}
          <p>Saves <b>{scene.name}</b> as a binary glTF (.glb) as it looks now: current pose, morphs and material settings, with its skeleton and skin weights, so it can be posed further in Blender or another tool.</p>
          {#if scene.stats}
            {@const s = scene.stats}
            <p class="muted small">{s.meshes} meshes · {s.triangles.toLocaleString()} triangles · {s.materials} materials · {s.bones} bones. Textures are embedded as PNG. Hidden objects are left out.</p>
          {/if}
          <div class="actions">
            <button onclick={close}>Cancel</button>
            <button onclick={saveScene} disabled={!!app.busy} title="Every figure, model, camera and light in one GLB, as the renderer has them">Export the whole scene…</button>
            <button class="primary" onclick={saveModel} disabled={!!app.busy}>Export GLB…</button>
          </div>
        {:else if native.props.length}
          <p class="muted">Select a figure or a model to export it on its own, or export everything in the scene.</p>
          <div class="actions">
            <button onclick={close}>Cancel</button>
            <button class="primary" onclick={saveScene} disabled={!!app.busy}>Export the whole scene…</button>
          </div>
        {:else}
          <p class="muted">The scene is empty.</p>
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

  /* focused only to hold the keyboard when nothing in it can take the focus */
  .panel:focus {
    outline: none;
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

  .actions {
    display: flex;
    justify-content: flex-end;
    gap: 8px;
    margin-top: 10px;
  }
</style>
