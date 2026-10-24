<script lang="ts">
  // The viewport: the renderer's frame stream, with the pointer and wheel forwarded to it (it owns
  // the camera), and files dropped on the window opened. Positions are in device pixels, as it
  // renders; the frame is the viewport's size in device pixels, capped at the Render tab's
  // Max resolution.
  import { onMount } from 'svelte'
  import { getCurrentWebview } from '@tauri-apps/api/webview'
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { discoverSamples, loadDroppedPaths } from '../lib/actions'
  import ViewGizmo from './ViewGizmo.svelte'
  import { lookThrough, setTransformMode, type TransformMode } from '../lib/native/sceneActions'
  import { PROTOCOL } from '../lib/native/props'

  let el = $state<HTMLDivElement | null>(null)
  let dragging = $state(false)
  const hasScene = $derived(native.props.length > 0)
  const cameras = $derived(native.props.filter((p) => p.kind === 'camera'))
  const viewCamera = $derived(native.viewCamera)
  const selected = $derived(native.prop(native.selectedProp))
  // the gizmo moves props everywhere but in the Pose and Material tabs
  const moving = $derived(!!selected && app.tab !== 'pose' && app.tab !== 'material')
  const MODES: { id: TransformMode; label: string; key: string }[] = [
    { id: 'move', label: 'Move', key: 'W' },
    { id: 'rotate', label: 'Rotate', key: 'E' },
    { id: 'scale', label: 'Scale', key: 'S' },
  ]
  const streamUrl = $derived(native.base ? native.url('/stream') : null)
  const loading = $derived.by(() => {
    const jobs = native.topics.jobs as Record<string, { label?: string; state?: string }> | undefined
    return Object.values(jobs ?? {}).find((j) => j?.state === 'running')?.label ?? null
  })

  /** Device pixels per CSS pixel of the frame: the display's, or less where Max resolution caps the frame. */
  let scale = $state(window.devicePixelRatio || 1)
  function frameScale(cssW: number, cssH: number) {
    const dpr = window.devicePixelRatio || 1
    const cap = app.settings.rtxMaxPixels > 0 ? app.settings.rtxMaxPixels * 1e6 : Infinity
    return Math.min(dpr, Math.sqrt(cap / Math.max(1, cssW * cssH)))
  }

  let measure = () => {}
  // a new Max resolution resizes the frame
  $effect(() => {
    void app.settings.rtxMaxPixels
    measure()
  })

  onMount(() => {
    let resizeTimer: ReturnType<typeof setTimeout> | undefined
    let unlisten: (() => void) | null = null
    let cancelled = false
    measure = () => {
      if (!el) return
      scale = frameScale(el.clientWidth, el.clientHeight)
      const w = el.clientWidth * scale
      const h = el.clientHeight * scale
      if (!native.base) void native.start(w, h)
      else {
        clearTimeout(resizeTimer)
        resizeTimer = setTimeout(() => native.resize(w, h), 150)
      }
    }
    const ro = new ResizeObserver(() => measure())
    ro.observe(el!)
    measure()
    discoverSamples().catch(() => {})
    // not passive: the wheel zooms the view, not the page
    el!.addEventListener('wheel', wheel, { passive: false })
    getCurrentWebview()
      .onDragDropEvent((e) => {
        const p = e.payload
        if (p.type === 'enter' || p.type === 'over') dragging = true
        else if (p.type === 'leave') dragging = false
        else if (p.type === 'drop') {
          dragging = false
          void loadDroppedPaths(p.paths)
        }
      })
      .then((u) => (cancelled ? u() : (unlisten = u)))
    if (import.meta.env.DEV) Object.assign(window, { __app: app, __native: native })
    return () => {
      cancelled = true
      unlisten?.()
      ro.disconnect()
      clearTimeout(resizeTimer)
      el?.removeEventListener('wheel', wheel)
    }
  })

  function at(e: PointerEvent | WheelEvent) {
    const r = el!.getBoundingClientRect()
    return { x: (e.clientX - r.left) * scale, y: (e.clientY - r.top) * scale, shift: e.shiftKey, ctrl: e.ctrlKey, alt: e.altKey }
  }

  function down(e: PointerEvent) {
    el!.setPointerCapture(e.pointerId)
    native.sendInput({ t: 'down', b: e.button, ...at(e) })
  }
  function move(e: PointerEvent) {
    if (e.buttons) native.sendInput({ t: 'move', ...at(e) })
  }
  function up(e: PointerEvent) {
    native.sendInput({ t: 'up', b: e.button, ...at(e) })
  }
  function wheel(e: WheelEvent) {
    e.preventDefault()
    // lines and pages to pixels, as a mouse notch is about 100
    const scale = e.deltaMode === 1 ? 33 : e.deltaMode === 2 ? 600 : 1
    native.sendInput({ t: 'wheel', dy: e.deltaY * scale, ...at(e) })
  }
</script>

<div
  class="host"
  bind:this={el}
  role="application"
  aria-label="3D viewport"
  onpointerdown={down}
  onpointermove={move}
  onpointerup={up}
  onpointercancel={up}
  onlostpointercapture={() => native.sendInput({ t: 'leave' })}
  oncontextmenu={(e) => e.preventDefault()}
  ondblclick={() => native.cmd('camera.frame', native.selectedProp ? { selected: true } : {}).catch(() => {})}
>
  {#if streamUrl}
    <img class="frame" src={streamUrl} alt="" draggable="false" />
  {/if}
  {#if native.base && app.settings.view.gizmo}
    <ViewGizmo />
  {/if}
  {#if native.base && hasScene}
    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <div class="overlay" onpointerdown={(e) => e.stopPropagation()} ondblclick={(e) => e.stopPropagation()}>
      <select
        value={viewCamera ?? ''}
        onchange={(e) => void lookThrough(e.currentTarget.value || null)}
        title="Look through a camera (0 cycles them, Numpad 5 back to the free view)"
      >
        <option value="">Perspective</option>
        {#each cameras as c (c.id)}<option value={c.id}>{c.name}{c.camera?.locked ? ' 🔒' : ''}</option>{/each}
      </select>
      {#if moving}
        <div class="seg">
          {#each MODES as m (m.id)}
            <button class:on={app.transformMode === m.id} onclick={() => setTransformMode(m.id)} title="{m.label} the selected prop ({m.key})">{m.label}</button>
          {/each}
        </div>
      {/if}
    </div>
  {/if}
  {#if native.base && native.rendererOutdated}
    <div class="hint">
      <p>The renderer is older than this app (protocol {native.protocol}, the app needs {PROTOCOL})</p>
      <p class="muted">Close the app, run <b>pnpm renderer:build</b> and start it again</p>
    </div>
  {:else if native.base && !hasScene && !loading && !app.busy}
    <div class="hint">
      <p>Drop a model here or use <b>Open</b> or the <b>Library</b></p>
      <p class="muted">DAZ .duf · glTF / GLB · OBJ · HDR / EXR environments · .fvscene</p>
    </div>
  {/if}
  {#if dragging}
    <div class="drop">Drop to open</div>
  {/if}
  {#if native.starting}
    <div class="msg"><span class="spinner"></span>Starting the renderer</div>
  {:else if loading || app.busy}
    <div class="msg"><span class="spinner"></span>{loading ?? app.busy}</div>
  {:else if native.error}
    <div class="msg error">
      {native.error}
      {#if !native.base}<button onpointerdown={(e) => e.stopPropagation()} onclick={() => native.start(native.size.width, native.size.height)}>Restart the renderer</button>{/if}
    </div>
  {/if}
</div>

<style>
  .host {
    position: relative;
    width: 100%;
    height: 100%;
    overflow: hidden;
    background: #101215;
    touch-action: none;
    cursor: grab;
  }

  .host:active {
    cursor: grabbing;
  }

  .frame {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    display: block;
    pointer-events: none;
    user-select: none;
  }

  .overlay {
    position: absolute;
    left: 10px;
    top: 10px;
    display: flex;
    gap: 6px;
    align-items: center;
    cursor: default;
  }

  .overlay select,
  .overlay button {
    background: rgb(20 22 26 / 0.8);
    font-size: 12px;
  }

  .overlay .seg {
    display: flex;
  }

  .overlay .seg button {
    border-radius: 0;
    padding: 3px 8px;
  }

  .overlay .seg button:first-child {
    border-radius: var(--radius) 0 0 var(--radius);
  }

  .overlay .seg button:last-child {
    border-radius: 0 var(--radius) var(--radius) 0;
  }

  .overlay .seg button + button {
    margin-left: -1px;
  }

  .overlay .seg button.on {
    background: var(--accent-2);
    border-color: var(--accent-2);
    color: white;
  }

  .hint {
    position: absolute;
    inset: 0;
    display: grid;
    place-content: center;
    text-align: center;
    pointer-events: none;
    color: var(--text);
  }

  .hint p {
    margin: 4px 0;
  }

  .drop {
    position: absolute;
    inset: 12px;
    display: grid;
    place-content: center;
    border: 2px dashed var(--accent);
    border-radius: 10px;
    background: rgb(77 163 255 / 0.08);
    color: var(--text);
    font-size: 16px;
    pointer-events: none;
  }

  .msg {
    position: absolute;
    left: 12px;
    bottom: 12px;
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 6px 10px;
    border-radius: 6px;
    background: rgb(0 0 0 / 0.6);
    color: var(--text);
    font-size: 12px;
  }

  .msg.error {
    color: var(--error);
    white-space: pre-wrap;
    max-width: 70%;
  }

  .spinner {
    width: 12px;
    height: 12px;
    border: 2px solid rgb(255 255 255 / 0.25);
    border-top-color: var(--accent);
    border-radius: 50%;
    animation: spin 0.8s linear infinite;
  }

  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }
</style>
