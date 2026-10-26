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
  import StatsOverlay from './StatsOverlay.svelte'
  import { lookThrough, setTransformMode, type TransformMode } from '../lib/native/sceneActions'
  import { PROTOCOL } from '../lib/native/props'
  import { viewportDown, viewportUp } from '../lib/undo/history.svelte'
  import { watchDisplayScale } from '../lib/displayScale'
  import { StreamRetry } from '../lib/streamRetry'

  let el = $state<HTMLDivElement | null>(null)
  let dragging = $state(false)
  const hasScene = $derived(native.props.length > 0)
  const cameras = $derived(native.props.filter((p) => p.kind === 'camera'))
  const viewCamera = $derived(native.viewCamera)
  const selected = $derived(native.prop(native.selectedProp))
  // the gizmo moves props everywhere but in the Pose and Material tabs
  const moving = $derived(!!selected && app.tab !== 'pose' && app.tab !== 'material' && app.tab !== 'clothes')
  const MODES: { id: TransformMode; label: string; key: string }[] = [
    { id: 'move', label: 'Move', key: 'W' },
    { id: 'rotate', label: 'Rotate', key: 'E' },
    { id: 'scale', label: 'Scale', key: 'S' },
  ]
  // a hidden or minimized window drops the stream: with no client the renderer paces itself to 10 fps
  // and encodes nothing, instead of refining and encoding at full speed for nobody
  let pageVisible = $state(!document.hidden)
  // a stream that drops while the renderer keeps its address is opened again (streamRetry.ts)
  let streamAttempt = $state(0)
  const retry = new StreamRetry((a) => (streamAttempt = a))
  $effect(() => {
    void native.base
    retry.reset()
  })
  const streamUrl = $derived(native.base && pageVisible ? native.url(streamAttempt ? `/stream?r=${streamAttempt}` : '/stream') : null)
  const loading = $derived(native.runningJob)

  /** Device pixels per CSS pixel of the frame: the display's, or less where Max resolution caps the frame. */
  let scale = $state(window.devicePixelRatio || 1)
  function frameScale(cssW: number, cssH: number) {
    const dpr = window.devicePixelRatio || 1
    const cap = app.settings.rtxMaxPixels > 0 ? app.settings.rtxMaxPixels * 1e6 : Infinity
    return Math.min(dpr, Math.sqrt(cap / Math.max(1, cssW * cssH)))
  }

  let measure = () => {}
  let autoStarted = false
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
      const s = frameScale(el.clientWidth, el.clientHeight)
      const w = el.clientWidth * s
      const h = el.clientHeight * s
      // the pointer's mapping changes with the frame it maps to: when the size goes out, not before,
      // so an event's coordinates and the size it is tagged with (`at`) agree
      const send = () => {
        scale = s
        return native.resize(w, h).catch((e) => console.warn('[viewport]', e))
      }
      // the renderer starts once on its own; after a failed start the Restart button starts it, not
      // every resize (each would spawn the process again and raise another error)
      if (!native.base && !autoStarted) {
        autoStarted = true
        scale = s
        void native.start(w, h)
      } else if (!native.base) void send()
      else {
        clearTimeout(resizeTimer)
        resizeTimer = setTimeout(() => void send(), 150)
      }
    }
    const ro = new ResizeObserver(() => measure())
    ro.observe(el!)
    // a monitor of another scale changes the device pixels, not the CSS size the observer sees
    const stopScale = watchDisplayScale(() => measure())
    measure()
    discoverSamples().catch(() => {})
    // not passive: the wheel zooms the view, not the page
    el!.addEventListener('wheel', wheel, { passive: false })
    const onVisibility = () => (pageVisible = !document.hidden)
    document.addEventListener('visibilitychange', onVisibility)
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
      stopScale()
      retry.reset()
      clearTimeout(resizeTimer)
      el?.removeEventListener('wheel', wheel)
      document.removeEventListener('visibilitychange', onVisibility)
    }
  })

  /** The pointer in the pixels of the frame the app asked for last, tagged with that frame's size (the renderer scales to the frame it draws). */
  function at(e: PointerEvent | WheelEvent) {
    const r = el!.getBoundingClientRect()
    return { x: (e.clientX - r.left) * scale, y: (e.clientY - r.top) * scale, w: native.size.width, h: native.size.height, shift: e.shiftKey, ctrl: e.ctrlKey, alt: e.altKey }
  }

  // The buttons held, as the renderer was told. A second button pressed while one is held fires no
  // pointerdown (nor pointerup when released before it): the change shows in `buttons` on a move
  let buttonsDown = 0
  const BUTTON_OF_BIT = [0, 2, 1] // bit 1 left, bit 2 right, bit 4 middle, in PointerEvent.button's numbering
  function syncButtons(e: PointerEvent) {
    const now = e.buttons
    for (let bit = 0; bit < 3; bit++) {
      const m = 1 << bit
      if (now & m && !(buttonsDown & m)) native.sendInput({ t: 'down', b: BUTTON_OF_BIT[bit], ...at(e) })
      else if (!(now & m) && buttonsDown & m) native.sendInput({ t: 'up', b: BUTTON_OF_BIT[bit], ...at(e) })
    }
    buttonsDown = now
  }

  function down(e: PointerEvent) {
    el!.setPointerCapture(e.pointerId)
    // a gizmo drag, a bone's rings or orbiting through an unlocked camera edit the scene: undo reads what changed
    viewportDown()
    syncButtons(e)
  }
  function move(e: PointerEvent) {
    if (e.buttons !== buttonsDown) syncButtons(e)
    if (e.buttons) native.sendInput({ t: 'move', ...at(e) })
  }
  function up(e: PointerEvent) {
    syncButtons(e)
    viewportUp()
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
  onlostpointercapture={() => {
    buttonsDown = 0
    native.sendInput({ t: 'leave' })
  }}
  oncontextmenu={(e) => e.preventDefault()}
  ondblclick={() => native.cmd('camera.frame', native.selectedProp ? { selected: true } : {}).catch(() => {})}
>
  {#if streamUrl}
    <img class="frame" src={streamUrl} alt="" draggable="false" onerror={() => native.base && retry.failed()} onload={() => retry.reset()} />
  {/if}
  {#if native.base && app.settings.view.gizmo}
    <ViewGizmo />
  {/if}
  {#if native.base && app.settings.view.stats}
    <StatsOverlay />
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
            <button class:on={app.transformMode === m.id} aria-pressed={app.transformMode === m.id} onclick={() => setTransformMode(m.id)} title="{m.label} the selected prop ({m.key})">{m.label}</button>
          {/each}
        </div>
      {/if}
      {#if native.rtxPhase === 'refining' || native.rtxPhase === 'done'}
        <span
          class="phase"
          class:done={native.rtxPhase === 'done'}
          role="status"
          title={native.rtxPhase === 'done' ? 'The still is as refined as the Render tab asks; anything that changes the view starts again' : 'The view is still: the path tracer is refining it (Render tab, Refine when still)'}
          >{native.rtxPhase === 'done' ? 'Refined' : 'Refining…'}</span
        >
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
      {#if !native.base || native.hung}<button onpointerdown={(e) => e.stopPropagation()} onclick={() => native.restart()}>Restart the renderer</button>{/if}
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

  .phase {
    padding: 3px 8px;
    border-radius: 999px;
    font-size: 11px;
    color: var(--muted);
    background: rgb(20 22 26 / 0.8);
    border: 1px solid var(--line);
  }

  .phase.done {
    color: var(--ok);
  }

  .overlay select,
  .overlay button {
    background: rgb(20 22 26 / 0.8);
    font-size: 12px;
  }

  .overlay .seg button {
    padding: 3px 8px;
  }

  /* over the overlay's translucent buttons, which outrank the shared rule in app.css */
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
    /* the renderer's log path, to copy */
    user-select: text;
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
