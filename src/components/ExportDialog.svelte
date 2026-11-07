<script lang="ts">
  // Export: an image at any resolution from the renderer, in the mode it is in, or the model as GLB.
  import { hasSurfaces } from '../lib/native/props'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import type { ExportImageSettings } from '../lib/ipc'
  import { exportModel, exportNativeImage, exportSequence, type SequenceKind } from '../lib/actions'
  import { clipTimes, currentClip, type ClipsTopic } from '../lib/sequence'
  import { reducedQuality } from '../lib/native/quality'
  import { trapFocus } from '../lib/trapFocus'
  import { exportSize, framedSize } from '../lib/frame'
  import Icon from './ui/Icon.svelte'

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
  // the renderer writes them itself; an EXR is the image before tone mapping, linear, for grading elsewhere
  const FORMATS = [
    { id: 'png', label: 'PNG (lossless)' },
    { id: 'jpeg', label: 'JPEG' },
    { id: 'exr', label: 'EXR (HDR, linear)' },
  ] as const
  /** The largest side the renderer's frame takes. */
  const MAX_SIZE = 8192

  // the viewport's size, in the frame's shape when the view is composed for one
  const viewportSize = () => framedSize({ w: native.size.width || 1920, h: native.size.height || 1080 }, app.settings.view.frame?.aspect ?? 0)

  const saved = app.settings.exportImage
  let width = $state(saved.width || viewportSize().w)
  let height = $state(saved.height || viewportSize().h)
  let useViewport = $state(saved.width === 0)
  let format = $state<ExportImageSettings['format']>(saved.format === 'jpeg' || saved.format === 'exr' ? saved.format : 'png')
  let lockAspect = $state(true)

  // one image, or a sequence: the free view turning about its target, or the current clip's frames
  let what = $state<'image' | SequenceKind>('image')
  let turnFrames = $state(36)
  let clipFps = $state(24)
  const TURN_FRAMES = [12, 24, 36, 72]
  const CLIP_FPS = [12, 24, 30]
  // a turntable orbits the free view; a camera being looked through has its own place
  const lookingThrough = $derived(!!native.viewCamera)
  const anim = $derived(native.topics.get('animation') as ClipsTopic<{ name: string; duration: number }> | undefined)
  const clip = $derived(currentClip(anim))
  const sequenceFrames = $derived(what === 'turntable' ? turnFrames : what === 'clip' ? clipTimes(clip?.duration ?? 0, clipFps).length : 1)

  let running = $state(false)
  /** Cancels a render under way: the Cancel button, Escape. */
  let abort: AbortController | null = null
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
  const reduced = $derived(reducedQuality(native.topics))
  /** What a render ended with, when it wasn't what it began with: memory ran out while it ran. */
  function warnIfReducedSince(began: string | undefined) {
    const now = reducedQuality(native.topics)?.text
    if (now && now !== began) app.notify(`GPU memory ran short during the render, so it may show less than it should: ${now}`, 'warn', 15000)
  }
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

  // (below the renderer's smallest side, 16, a number typed is taken as 16)
  function setWidth(v: number) {
    if (!Number.isFinite(v) || v <= 0) return
    v = Math.max(16, v)
    if (lockAspect && width > 0) height = Math.round((v * height) / width)
    width = Math.round(v)
    useViewport = false
  }

  function setHeight(v: number) {
    if (!Number.isFinite(v) || v <= 0) return
    v = Math.max(16, v)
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

  async function renderSequence() {
    if (running || what === 'image') return
    const { w, h } = exportSize(size, MAX_SIZE)
    app.updateSettings({ exportImage: { width: useViewport ? 0 : width, height: useViewport ? 0 : height, format } })
    running = true
    label = 'Starting'
    abort = new AbortController()
    const signal = abort.signal
    const began = reduced?.text
    try {
      const done = await exportSequence({ kind: what, frames: turnFrames, fps: clipFps, width: w, height: h, format, signal }, (l) => (label = l))
      if (done) {
        warnIfReducedSince(began)
        const r = done.result
        const saved = `${r.saved} frame${r.saved === 1 ? '' : 's'} in ${done.dir}`
        if (r.cancelled) app.notify(`Sequence cancelled: ${saved}`, 'warn')
        else if (r.unconverged) app.notify(`Saved ${saved}; ${r.unconverged} before they finished refining`, 'error', 10000)
        else app.notify(`Saved ${saved}`)
        if (!r.cancelled) app.exportOpen = false
      }
    } catch (e) {
      app.notify(`Sequence export failed: ${(e as Error).message ?? e}`, 'error', 10000)
    } finally {
      running = false
      abort = null
    }
  }

  async function renderImage() {
    if (running) return
    if (what !== 'image') return renderSequence()
    const { w, h } = exportSize(size, MAX_SIZE)
    app.updateSettings({ exportImage: { width: useViewport ? 0 : width, height: useViewport ? 0 : height, format } })
    running = true
    label = 'Starting'
    abort = new AbortController()
    const signal = abort.signal
    const began = reduced?.text
    try {
      const saved = await exportNativeImage({ width: w, height: h, format, signal }, (l) => (label = l))
      if (signal.aborted) app.notify('Image export cancelled')
      if (saved) {
        warnIfReducedSince(began)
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
      <span class="badge-icon"><Icon name="export" size={16} /></span>
      <h2>Export</h2>
      <div class="seg tabs" role="tablist">
        <button role="tab" aria-selected={tab === 'image'} class:on={tab === 'image'} onclick={() => (tab = 'image')} disabled={running}><Icon name="image" size={13} />Image</button>
        <button role="tab" aria-selected={tab === 'model'} class:on={tab === 'model'} onclick={() => (tab = 'model')} disabled={running}><Icon name="cube" size={13} />Model</button>
      </div>
      <div class="grow"></div>
      <button class="ghost icon" onclick={close} disabled={running} aria-label="Close"><Icon name="close" size={15} /></button>
    </header>

    {#if tab === 'image'}
      <div class="body">
          <label class="field">
            <span>Size</span>
            <select value={preset} onchange={(e) => pickPreset(e.currentTarget.value)} disabled={running}>
              {#each PRESETS as p (p.label)}<option value={p.label}>{p.label}</option>{/each}
              {#if preset === 'Custom'}<option value="Custom">Custom</option>{/if}
            </select>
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
          <label
            class="field"
            title="EXR keeps the light itself: the denoised image with the exposure and white balance, linear half floats with nothing clipped, before the tone curve and the grading, for compositing or grading elsewhere"
          >
            <span>Format</span>
            <select bind:value={format} disabled={running}>
              {#each FORMATS as f (f.id)}<option value={f.id}>{f.label}</option>{/each}
            </select>
          </label>
          <label class="field">
            <span>Render</span>
            <select bind:value={what} disabled={running}>
              <option value="image">One image</option>
              <option value="turntable" disabled={lookingThrough}>Turntable{lookingThrough ? ' (free view only)' : ''}</option>
              <option value="clip" disabled={!clip}>Clip sequence{clip ? '' : ' (no clip)'}</option>
            </select>
          </label>
          {#if what === 'turntable'}
            <label class="field" title="Views around the camera's target, turning about the vertical; the first is the view now">
              <span>Frames</span>
              <select value={String(turnFrames)} onchange={(e) => (turnFrames = Number(e.currentTarget.value))} disabled={running}>
                {#each TURN_FRAMES as n (n)}<option value={String(n)}>{n} ({(360 / n).toFixed(0)}° apart)</option>{/each}
              </select>
            </label>
          {:else if what === 'clip' && clip}
            <label class="field" title="Frames of the clip playing in the Anim tab, from its start">
              <span>Frame rate</span>
              <select value={String(clipFps)} onchange={(e) => (clipFps = Number(e.currentTarget.value))} disabled={running}>
                {#each CLIP_FPS as f (f)}<option value={String(f)}>{f} fps</option>{/each}
              </select>
            </label>
          {/if}

          <p class="muted small">
            Path traced, the still left to refine first. The framing
            follows the image's aspect ratio around the current camera. {megapixels.toFixed(1)} MP.
            {#if what !== 'image'}{sequenceFrames} numbered files go into a folder you pick{what === 'clip' && clip ? `, ${clip.name} at ${clipFps} fps` : ''}; each frame refines to its still first.{/if}
          </p>
          {#if tooBig}<p class="warn small">The renderer takes at most {MAX_SIZE} pixels per side; the image is made {exportSize(size, MAX_SIZE).w} × {exportSize(size, MAX_SIZE).h}, its shape kept.</p>{/if}
          {#if memory?.over}<p class="warn small">This size needs about {memory.needGB.toFixed(1)} GB more of GPU memory and {memory.freeGB.toFixed(1)} GB is free: the renderer will refuse it. Free memory (a smaller viewport, fewer figures) or pick a smaller size.</p>{/if}
          {#if reduced}<p class="warn small">To fit GPU memory, this will render with less than the scene has: {reduced.text}. Close what else is using the GPU: all of it comes back by itself.</p>{/if}

          {#if running}
            <div class="progress row">
              <span class="spinner"></span><span class="small">{label}…</span>
            </div>
          {/if}

          <div class="actions">
            <button onclick={close} title={running ? 'Stop the render; nothing is saved' : undefined}>Cancel</button>
            <button class="primary" onclick={renderImage} disabled={!native.base || running || (what === 'turntable' && lookingThrough) || (what === 'clip' && !clip)}><Icon name="image" size={14} />{what === 'image' ? 'Render and save…' : `Render ${sequenceFrames} frames…`}</button>
          </div>
      </div>
    {:else}
      <div class="body">
        {#if scene && hasSurfaces(scene.kind)}
          <p>Saves <b>{scene.name}</b> as a binary glTF (.glb) as it looks now: current pose, morphs and material settings, with its skeleton and skin weights, so it can be posed further in Blender or another tool.</p>
          {#if scene.stats}
            {@const s = scene.stats}
            <p class="muted small">{s.meshes} meshes · {s.triangles.toLocaleString()} triangles · {s.materials} materials · {s.bones} bones. Textures are embedded as PNG. Hidden objects are left out.</p>
          {/if}
          <div class="actions">
            <button onclick={close}>Cancel</button>
            <button onclick={saveScene} disabled={!!app.busy} title="Every figure, model, camera and light in one GLB, as the renderer has them">Export the whole scene…</button>
            <button class="primary" onclick={saveModel} disabled={!!app.busy}><Icon name="export" size={14} />Export GLB…</button>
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
    z-index: 40;
  }

  .panel {
    width: min(540px, 94vw);
    background: var(--panel);
    border: 1px solid var(--line-2);
    border-radius: 14px;
    overflow: hidden;
    box-shadow: var(--shadow-2);
    animation: rise-in 0.16s var(--ease);
  }

  /* focused only to hold the keyboard when nothing in it can take the focus */
  .panel:focus {
    outline: none;
  }

  header {
    padding: 12px 14px 12px 16px;
    border-bottom: 1px solid var(--line);
  }

  .badge-icon {
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: 8px;
    color: var(--accent);
    background: var(--accent-soft);
  }

  h2 {
    font-size: 15px;
    font-weight: 600;
    margin: 0 10px 0 0;
  }

  .tabs {
    width: 200px;
  }

  .body {
    padding: 14px 18px 18px;
    display: grid;
    gap: 4px;
  }

  .body p {
    margin: 4px 0;
    line-height: 1.5;
  }

  .field > select {
    grid-column: 2 / 4;
  }

  .small {
    font-size: 11.5px;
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
    margin-top: 6px;
    padding: 8px 10px;
    border-radius: var(--radius);
    background: var(--accent-soft);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    gap: 8px;
    margin-top: 14px;
    padding-top: 14px;
    border-top: 1px solid var(--line);
  }
</style>
