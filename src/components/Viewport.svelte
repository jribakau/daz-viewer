<script lang="ts">
  // The viewport: the renderer's frames, presented natively under the page, with the pointer and
  // wheel forwarded to it (it owns the camera), and files dropped on the window opened. Positions are in device pixels, as it
  // renders; the frame is the viewport's size in device pixels, capped at the Render tab's
  // Max resolution.
  import { onMount, untrack } from 'svelte'
  import { getCurrentWebview } from '@tauri-apps/api/webview'
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { discoverSamples, loadDroppedPaths } from '../lib/actions'
  import Icon from './ui/Icon.svelte'
  import { gizmoActive, menuItem } from '../lib/commands.svelte'
  import ViewGizmo from './ViewGizmo.svelte'
  import DisplayMenu from './DisplayMenu.svelte'
  import GizmoOptions from './GizmoOptions.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import Menu, { SEP, type MenuEntry } from './ui/Menu.svelte'
  import StatsOverlay from './StatsOverlay.svelte'
  import { shaderBadge } from '../lib/native/shaderWork'
  import { pastGpuMemory, reducedQuality } from '../lib/native/quality'
  import { lookThrough, selectedPart, setTransformMode, type TransformMode, toggleIsolate } from '../lib/native/sceneActions'
  import { PROTOCOL } from '../lib/native/props'
  import { watchDisplayScale } from '../lib/displayScale'
  import { buttonChanges, heldButtons } from '../lib/viewportButtons'
  import { hoverShown, viewportCursor } from '../lib/viewportCursor'
  import { viewportMessage } from '../lib/viewportMessage'
  import { invoke } from '@tauri-apps/api/core'
  import { connect, layoutFor, presentFailure, type AttachAnswer, type Layout, type PresentStatus } from '../lib/native/presenter'
  import { defaultFrame, FRAME_ASPECTS, fitRect, frameLabel, guideRect, type Rect } from '../lib/frame'
  import { wipe } from '../lib/native/wipe.svelte'
  import { readout } from '../lib/native/pixelReadout.svelte'
  import PixelReadoutCard from './PixelReadoutCard.svelte'
  import PlayHud from './PlayHud.svelte'
  import { play } from '../lib/play.svelte'

  let el = $state<HTMLDivElement | null>(null)
  let dragging = $state(false)
  // The frame (lib/frame.ts). Fitted, the renderer's picture is the stage, the largest rectangle of the
  // frame's shape in the viewport, with bars around it; as a guide the stage is the whole viewport and
  // the renderer widens its view to hold the frame, drawn over it.
  const frame = $derived(app.settings.view.frame ?? defaultFrame)
  // play mode fills the screen: no frame then
  const fitted = $derived(!play.on && frame.aspect > 0 && frame.mode === 'fit')
  const guided = $derived(!play.on && frame.aspect > 0 && frame.mode === 'guide')
  /** Where the renderer's picture is in the viewport, in CSS pixels. */
  let stage = $state<Rect>({ x: 0, y: 0, w: 0, h: 0 })
  const gate = $derived.by<Rect | null>(() => {
    if (fitted) return stage
    if (!guided || stage.w <= 0 || stage.h <= 0) return null
    const r = guideRect(stage.w / stage.h, frame.aspect)
    return { x: stage.x + r.x * stage.w, y: stage.y + r.y * stage.h, w: r.w * stage.w, h: r.h * stage.h }
  })
  function setFrame(patch: Partial<typeof frame>) {
    app.setView({ frame: { ...frame, ...patch } })
  }
  const cameras = $derived(native.props.filter((p) => p.kind === 'camera'))
  const viewCamera = $derived(native.viewCamera)
  const shaderNote = $derived(shaderBadge(native.shaderWork))
  const reduced = $derived(reducedQuality(native.topics))
  const pastMemory = $derived(pastGpuMemory(native.topics))
  // the gizmo moves props everywhere but in the Pose, Physics, Material and Wardrobe tabs
  const moving = $derived(gizmoActive())
  // the standard views and framing, as commands, so the menu shows their keys
  const viewsMenu = $derived<MenuEntry[]>([
    ...['view.front', 'view.back', 'view.right', 'view.left', 'view.top', 'view.bottom', 'view.threeQuarter'].map(menuItem),
    SEP,
    menuItem('view.frameAll'),
    menuItem('view.frameSelected'),
  ])
  const MODES: { id: TransformMode; label: string; key: string }[] = [
    { id: 'move', label: 'Move', key: 'W' },
    { id: 'rotate', label: 'Rotate', key: 'E' },
    { id: 'scale', label: 'Scale', key: 'R' },
  ]
  // Native presentation (lib/native/presenter.ts, src-tauri/src/viewport.rs): the renderer presents
  // into a layer under the page, which goes transparent over the viewport. It is the only view: each
  // renderer session is attached until it takes (`connect`). An attach the renderer's loop has no time
  // for yet lands when it comes back (a start that builds the ray-tracing pipeline holds it a minute);
  // one that fails, or a renderer that stops presenting by itself (a lost device), is tried again.
  // A hidden or minimized window is not presented to: the renderer paces itself to 10 fps meanwhile.
  let presentChecked = $state(false)
  /** Why this window has no layer to present into (viewport_status), or null. */
  let presentUnavailable = $state<string | null>(null)
  let presenting = $state(false)
  /** The failure an attach is being tried again after, or null. */
  let presentTrouble = $state<string | null>(null)
  let connectedFor: string | null = null
  // a new attach loop ends the one before; so does the viewport going
  let session = 0

  /** The stage in the window's client pixels: where the layer goes, and the swapchain's size. */
  function stageLayout(): Layout {
    const r = el!.getBoundingClientRect()
    return layoutFor({ left: r.left + stage.x, top: r.top + stage.y, width: stage.w, height: stage.h }, window.devicePixelRatio || 1)
  }
  /** The layer follows the viewport, and the renderer's swapchain takes its size (it stretches the frame over it). */
  function placeLayer() {
    if (!el || !presenting || !native.base) return
    const l = stageLayout()
    invoke('viewport_layout', { x: l.x, y: l.y }).catch((e) => console.warn('[viewport]', e))
    if (l.width > 0 && l.height > 0) fetch(native.url(`/present/view?w=${l.width}&h=${l.height}`), { method: 'POST' }).catch(() => {})
  }
  function setPresenting(on: boolean) {
    presenting = on
    document.documentElement.classList.toggle('native-present', on)
    if (on) {
      placeLayer()
      if (document.hidden) invoke('viewport_visible', { visible: false }).catch(() => {})
    }
  }
  const presentStatus = (): Promise<PresentStatus | null> =>
    fetch(native.url('/present'))
      .then((r) => (r.ok ? r.json() : null))
      .catch(() => null)
  /** Attaches the renderer at `base` until it presents (presenter.ts's connect). */
  function startConnect(base: string) {
    const mine = ++session
    const alive = () => mine === session && native.base === base
    void connect({
      attach: () => invoke<AttachAnswer>('viewport_attach'),
      status: presentStatus,
      sleep: (ms) => new Promise((done) => setTimeout(done, ms)),
      alive,
      trouble: (why) => {
        if (!alive()) return
        presentTrouble = why
        if (why) console.warn('[viewport] native presentation, trying again:', why)
      },
    }).then((ok) => {
      if (ok && alive()) setPresenting(true)
    })
  }
  // each renderer session is attached; a stopped one lets its surface go
  $effect(() => {
    const base = native.base
    if (!presentChecked || presentUnavailable || base === connectedFor) return
    connectedFor = base
    untrack(() => {
      presentTrouble = null
      if (presenting) setPresenting(false)
      if (base) startConnect(base)
      else {
        session++
        invoke('viewport_detach').catch(() => {})
      }
    })
  })
  // a renderer that stopped presenting by itself (frame_present.cpp detaches on a failure) says why,
  // and is attached again
  $effect(() => {
    const base = native.base
    if (!presenting || !base) return
    const timer = setInterval(async () => {
      const why = presentFailure(await presentStatus())
      if (!why || !presenting || native.base !== base) return
      setPresenting(false)
      presentTrouble = why
      console.warn('[viewport] native presentation stopped, attaching again:', why)
      startConnect(base)
    }, 2000)
    return () => clearInterval(timer)
  })
  const loading = $derived(native.runningJob)
  const message = $derived(
    viewportMessage({ hung: native.hung, starting: native.starting, busy: !!(loading || app.busy), error: !!native.error, connecting: !!native.base && !presenting && presentChecked }),
  )

  /** Device pixels per CSS pixel of the frame: the display's, or less where Max resolution caps the frame. */
  let scale = $state(window.devicePixelRatio || 1)
  function frameScale(cssW: number, cssH: number) {
    const dpr = window.devicePixelRatio || 1
    const cap = app.settings.rtxMaxPixels > 0 ? app.settings.rtxMaxPixels * 1e6 : Infinity
    return Math.min(dpr, Math.sqrt(cap / Math.max(1, cssW * cssH)))
  }

  let measure = () => {}
  let autoStarted = false
  // a new Max resolution resizes the frame, and so does a frame fitted or let go. Untracked: measure()
  // reads the stage it writes, so tracking it would run this again and again, a resize each time.
  $effect(() => {
    void app.settings.rtxMaxPixels
    void fitted
    void frame.aspect
    // an export held the frame's size: the viewport's comes back, whatever the window did meanwhile
    void native.sizeHeld
    untrack(() => measure())
  })
  // a guide widens the renderer's view to hold the frame; none, or a fitted one, leaves it its own
  $effect(() => {
    const frameAspect = guided ? frame.aspect : 0
    if (native.base) native.cmd('view.set', { frameAspect }).catch((e) => console.warn('[viewport]', e))
  })

  onMount(() => {
    let resizeTimer: ReturnType<typeof setTimeout> | undefined
    let unlisten: (() => void) | null = null
    let cancelled = false
    invoke<{ available: boolean; reason: string | null }>('viewport_status')
      .then((s) => {
        presentUnavailable = s.available ? null : (s.reason ?? 'no composition layer')
        if (presentUnavailable) console.warn('[viewport] no native presentation:', presentUnavailable)
      })
      .catch((e) => (presentUnavailable = String(e)))
      .finally(() => (presentChecked = true))
    measure = () => {
      if (!el) return
      stage = fitted ? fitRect(el.clientWidth, el.clientHeight, frame.aspect) : { x: 0, y: 0, w: el.clientWidth, h: el.clientHeight }
      // the layer and the swapchain follow now; the frame's new size follows the debounce
      placeLayer()
      const s = frameScale(stage.w, stage.h)
      // at full resolution the frame is the swapchain's size to the pixel (its edges rounded as the
      // layer's are), so it shows 1:1 and isn't stretched by a row; one capped smaller is scaled anyway
      const full = s >= (window.devicePixelRatio || 1)
      const l = full ? stageLayout() : null
      const w = l ? l.width : Math.round(stage.w * s)
      const h = l ? l.height : Math.round(stage.h * s)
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
      else if (native.sizeHeld) clearTimeout(resizeTimer)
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
    // play mode locks the pointer to the view (lib/play.svelte.ts)
    play.attach(el!)
    // ahead of the shortcuts (App.svelte's window keydown), which the fly keys would otherwise run
    window.addEventListener('keydown', flyKey, true)
    window.addEventListener('keyup', flyKey, true)
    window.addEventListener('blur', flyStop)
    // Ctrl and Shift change what a click does, and so the cursor, with the pointer at rest too
    window.addEventListener('keydown', syncMods, true)
    window.addEventListener('keyup', syncMods, true)
    window.addEventListener('blur', dropMods)
    const onVisibility = () => {
      if (presenting) invoke('viewport_visible', { visible: !document.hidden }).catch(() => {})
    }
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
      session++
      clearTimeout(resizeTimer)
      el?.removeEventListener('wheel', wheel)
      void play.stop()
      play.attach(null)
      window.removeEventListener('keydown', flyKey, true)
      window.removeEventListener('keyup', flyKey, true)
      window.removeEventListener('blur', flyStop)
      window.removeEventListener('keydown', syncMods, true)
      window.removeEventListener('keyup', syncMods, true)
      window.removeEventListener('blur', dropMods)
      flyStop()
      document.removeEventListener('visibilitychange', onVisibility)
    }
  })

  /** The pointer in the pixels of the frame the app asked for last, tagged with that frame's size (the renderer scales to the frame it draws). */
  function at(e: MouseEvent) {
    return { ...atPoint(e.clientX, e.clientY), shift: e.shiftKey, ctrl: e.ctrlKey, alt: e.altKey }
  }
  function atPoint(clientX: number, clientY: number) {
    const r = el!.getBoundingClientRect()
    return { x: (clientX - r.left - stage.x) * scale, y: (clientY - r.top - stage.y) * scale, w: native.size.width, h: native.size.height }
  }

  // The buttons held, as the renderer was told. A second button pressed while one is held fires no
  // pointerdown (nor pointerup when released before it): the change shows in `buttons` on a move
  let buttonsDown = $state(0)
  // The cursor (lib/viewportCursor.ts): an arrow where a click selects, a hand with Alt, where a drag
  // moves the camera (an editor's scheme: the renderer's camera_controls), the drag's own once it is on
  let mods = $state({ ctrl: false, shift: false, alt: false })
  function syncMods(e: KeyboardEvent | MouseEvent) {
    // Alt over the view is the camera's, not the window's menu key
    if (e.type === 'keydown' && (e as KeyboardEvent).key === 'Alt' && pointer) e.preventDefault()
    if (mods.ctrl === e.ctrlKey && mods.shift === e.shiftKey && mods.alt === e.altKey) return
    mods = { ctrl: e.ctrlKey, shift: e.shiftKey, alt: e.altKey }
    syncHover()
  }
  function dropMods() {
    mods = { ctrl: false, shift: false, alt: false }
    syncHover()
  }

  // Holding Ctrl outlines what is under the pointer, what a Ctrl+click there selects (the renderer's
  // hover, held on): the pointer's place goes to it while Ctrl is held, and its leaving when Ctrl is
  // let go, the pointer leaves or a button goes down (the renderer drops the outline on a press too)
  let pointer: { x: number; y: number } | null = null
  let hovering = false
  function syncHover() {
    const shown = hoverShown({ ctrl: mods.ctrl, inside: !!pointer, buttons: buttonsDown, readout: readout.on, placing: !!placing })
    if (shown && pointer) native.sendInput({ t: 'hover', ...atPoint(pointer.x, pointer.y) })
    else if (hovering) native.sendInput({ t: 'hover' })
    hovering = shown
  }
  const heldBy = (e: PointerEvent) => heldButtons(e.buttons, el!.hasPointerCapture(e.pointerId))
  function syncButtons(e: PointerEvent) {
    const now = heldBy(e)
    for (const change of buttonChanges(buttonsDown, now)) native.sendInput({ ...change, ...at(e) })
    buttonsDown = now
    if (!flying()) flyStop()
  }

  // Flying (applyFly in the renderer's fv_host_live.cpp): with the right button held, W A S D move
  // the view, E and Q raise and lower it, and Shift speeds it up, as in a game engine's editor. The
  // keys are the viewport's while the button is held, so W and E don't also switch the gizmo. The
  // held keys go to the renderer each frame, and it stops on its own when they stop coming.
  const FLY_KEYS: Record<string, [number, number, number]> = {
    KeyD: [1, 0, 0],
    KeyA: [-1, 0, 0],
    KeyE: [0, 1, 0],
    KeyQ: [0, -1, 0],
    KeyW: [0, 0, 1],
    KeyS: [0, 0, -1],
  }
  const flyKeys = new Set<string>()
  let flyFast = false
  let flyFrame = 0
  const flying = () => (buttonsDown & 2) !== 0
  function sendFly() {
    const m = [0, 0, 0]
    for (const k of flyKeys) FLY_KEYS[k].forEach((v, i) => (m[i] += v))
    native.sendInput({ t: 'fly', m, fast: flyFast })
  }
  function flyTick() {
    flyFrame = 0
    if (!flying() || !flyKeys.size) return
    sendFly()
    flyFrame = requestAnimationFrame(flyTick)
  }
  function flyKey(e: KeyboardEvent) {
    if (!flying()) return
    flyFast = e.shiftKey
    if (!(e.code in FLY_KEYS)) return
    e.preventDefault()
    e.stopPropagation()
    if (e.type === 'keydown') flyKeys.add(e.code)
    else flyKeys.delete(e.code)
    if (!flyKeys.size) sendFly()
    else if (!flyFrame) flyTick()
  }
  function flyStop() {
    cancelAnimationFrame(flyFrame)
    flyFrame = 0
    if (!flyKeys.size) return
    flyKeys.clear()
    sendFly()
  }

  // Shift+drag with something selected places it where the pointer meets the scene (prop.place): its
  // bottom middle on the surface under the pointer, else on the ground. The drag is the app's, not the
  // renderer's camera, and one step of the history; a frame's moves go as one
  let placing = $state<{ id: string } | null>(null)
  const cursor = $derived(
    viewportCursor({
      buttons: buttonsDown,
      ctrl: mods.ctrl,
      shift: mods.shift,
      alt: mods.alt,
      readout: readout.on,
      canPlace: native.selectedProps.length > 0 && moving && !selectedPart(),
      placing: !!placing,
    }),
  )
  const place = frameBatch<{ x: number; y: number; w: number; h: number; end: boolean }>((latest) => {
    const p = latest.get('at')
    if (!p || !placing) return
    const id = placing.id
    if (p.end) placing = null
    return native.cmd('prop.place', { props: native.selectedProps, x: p.x, y: p.y, w: p.w, h: p.h, gesture: { id, end: p.end } }).catch((e) => app.notify(String((e as Error).message ?? e), 'error'))
  })
  const placeAt = (e: PointerEvent, end = false) => {
    const a = at(e)
    place.push('at', { x: a.x, y: a.y, w: a.w, h: a.h, end })
  }

  // where the left button went down: released within a few pixels of it, a click, which the pixel
  // readout reads out (the renderer then selects nothing: view.set select)
  let pressedAt: { x: number; y: number } | null = null
  function down(e: PointerEvent) {
    // play mode's: a click takes the pointer back when the lock was refused or lost
    if (play.on) {
      if (!play.locked) play.lock()
      return
    }
    el!.setPointerCapture(e.pointerId)
    syncMods(e)
    // not with Ctrl (a Ctrl+click) or Alt (an orbit), nor with a part of a set selected, which the
    // slide would carry the whole set for
    if (e.button === 0 && e.shiftKey && !e.ctrlKey && !e.altKey && native.selectedProps.length && moving && !readout.on && !selectedPart()) {
      placing = { id: `place:${Date.now()}` }
      placeAt(e)
      return
    }
    pressedAt = e.button === 0 ? { x: e.clientX, y: e.clientY } : null
    syncButtons(e)
    // the renderer let the outline go with the press
    hovering = false
  }
  function move(e: PointerEvent) {
    if (play.on) return
    syncMods(e)
    if (placing) return placeAt(e)
    const held = heldBy(e)
    if (held !== buttonsDown) syncButtons(e)
    pointer = { x: e.clientX, y: e.clientY }
    if (held) {
      hovering = false
      native.sendInput({ t: 'move', ...at(e) })
    } else syncHover()
  }
  function up(e: PointerEvent) {
    if (play.on) return
    if (placing) {
      placeAt(e, true)
      place.flush()
      return
    }
    syncButtons(e)
    // Ctrl still held after the click: what is under the pointer is outlined again
    syncHover()
    const press = pressedAt
    pressedAt = null
    if (!readout.on || !press || e.button !== 0 || Math.hypot(e.clientX - press.x, e.clientY - press.y) >= 4) return
    const a = at(e)
    if (a.x < 0 || a.y < 0 || a.x > a.w || a.y > a.h) return
    const r = el!.getBoundingClientRect()
    readout.read(a, { x: e.clientX - r.left, y: e.clientY - r.top })
  }
  // The wipe's divider: dragged by its handle, never the camera
  let wiping = false
  function wipeDown(e: PointerEvent) {
    e.stopPropagation()
    if (e.button !== 0) return
    wiping = true
    ;(e.currentTarget as Element).setPointerCapture(e.pointerId)
  }
  function wipeMove(e: PointerEvent) {
    e.stopPropagation()
    if (!wiping || !el || stage.w <= 0) return
    const r = el.getBoundingClientRect()
    wipe.move((e.clientX - r.left - stage.x) / stage.w)
  }
  function wipeUp(e: PointerEvent) {
    e.stopPropagation()
    wiping = false
  }
  function wheel(e: WheelEvent) {
    e.preventDefault()
    if (play.on) return play.wheel(e)
    // lines and pages to pixels, as a mouse notch is about 100
    const scale = e.deltaMode === 1 ? 33 : e.deltaMode === 2 ? 600 : 1
    native.sendInput({ t: 'wheel', dy: e.deltaY * scale, ...at(e) })
  }
</script>

<div
  class="host"
  style:cursor={play.on ? 'none' : cursor}
  bind:this={el}
  role="application"
  aria-label="3D viewport"
  onpointerdown={down}
  onpointermove={move}
  onpointerup={up}
  onpointercancel={up}
  onlostpointercapture={() => {
    buttonsDown = 0
    flyStop()
    native.sendInput({ t: 'leave' })
  }}
  onpointerleave={() => {
    // nothing is under a pointer that left
    pointer = null
    syncHover()
  }}
  oncontextmenu={(e) => e.preventDefault()}
  ondblclick={(e) => !play.on && native.sendInput({ t: 'dblclick', ...at(e) })}
>
  {#if native.base && gate}
    <div class="gate" class:fitted style:left="{gate.x}px" style:top="{gate.y}px" style:width="{gate.w}px" style:height="{gate.h}px">
      {#if guided}<span class="gate-label">{frameLabel(frame.aspect)}</span>{/if}
    </div>
  {/if}
  {#if native.base && wipe.on && stage.w > 0}
    <div class="wipe" style:left="{stage.x + wipe.at * stage.w}px" style:top="{stage.y}px" style:height="{stage.h}px">
      <span class="wipe-label kept">Kept</span>
      <span class="wipe-label live">Live</span>
      <!-- svelte-ignore a11y_no_static_element_interactions -->
      <div
        class="wipe-handle"
        title="Drag to compare the kept frame (left) with the live image (right)"
        onpointerdown={wipeDown}
        onpointermove={wipeMove}
        onpointerup={wipeUp}
        onpointercancel={wipeUp}
        ondblclick={(e) => e.stopPropagation()}
      >
        <Icon name="chevron-left" size={12} stroke={2.4} /><Icon name="chevron-right" size={12} stroke={2.4} />
      </div>
      <button class="wipe-end" title="End the wipe" aria-label="End the wipe" onpointerdown={(e) => e.stopPropagation()} onclick={() => wipe.end()}>
        <Icon name="close" size={12} stroke={2.4} />
      </button>
    </div>
  {/if}
  {#if native.base && app.settings.view.gizmo}
    <ViewGizmo />
  {/if}
  {#if native.base && app.settings.view.stats}
    <StatsOverlay />
  {/if}
  {#if native.base && readout.on}
    <PixelReadoutCard width={stage.x + stage.w} height={stage.y + stage.h} />
  {/if}
  {#if native.base && play.on}
    <PlayHud />
  {/if}
  {#if native.base && !play.on}
    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <div class="overlay" onpointerdown={(e) => e.stopPropagation()} ondblclick={(e) => e.stopPropagation()}>
      <div class="bar">
        <span class="cam-icon"><Icon name={viewCamera ? 'camera' : 'viewfinder'} size={14} /></span>
        <select
          class="cam"
          value={viewCamera ?? ''}
          onchange={(e) => void lookThrough(e.currentTarget.value || null)}
          title="Look through a camera (0 cycles them, Numpad 5 back to the free view)"
          aria-label="View"
        >
          <option value="">Perspective</option>
          {#each cameras as c (c.id)}<option value={c.id}>{c.name}{c.camera?.locked ? ' (locked)' : ''}</option>{/each}
        </select>
        <Menu items={viewsMenu} label="Views" variant="ghost" title="Front, side, top and three-quarter views, and framing">
          {#snippet trigger()}<Icon name="cube" size={15} /><Icon name="chevron-down" size={11} stroke={2.2} />{/snippet}
        </Menu>
        <select
          class="cam aspect"
          value={String(frame.aspect)}
          onchange={(e) => setFrame({ aspect: Number(e.currentTarget.value) })}
          title="The aspect ratio to compose for: what an export of that shape captures"
          aria-label="Frame"
        >
          <option value="0">Free</option>
          {#each FRAME_ASPECTS as a (a.label)}<option value={String(a.aspect)} title={a.title}>{a.label}</option>{/each}
        </select>
        {#if frame.aspect > 0}
          <button
            class="icon"
            class:on={fitted}
            aria-pressed={fitted}
            onclick={() => setFrame({ mode: fitted ? 'guide' : 'fit' })}
            title={fitted ? 'The view is the frame. Click to show the frame as a rectangle in the whole view' : 'The frame is a rectangle in the view. Click to make the view the frame, with bars around it'}
            aria-label="Fit the view to the frame"
          >
            <Icon name="viewfinder" size={15} />
          </button>
        {/if}
        <span class="div"></span>
        <button class="icon" onclick={() => native.cmd('camera.frame', native.selectedProp ? { selected: true } : {}).catch(() => {})} title={native.selectedProp ? 'Frame the selection (F; Shift+F the whole scene)' : 'Frame the whole scene (F)'} aria-label="Frame">
          <Icon name="frame" size={15} />
        </button>
        {#if native.selectedProp || native.solo.length}
          <button
            class="icon"
            class:on={native.solo.length > 0}
            aria-pressed={native.solo.length > 0}
            onclick={toggleIsolate}
            title={native.solo.length ? 'Show everything again (I)' : 'Isolate: show only the selection, with what rides on it (I)'}
            aria-label="Isolate"
          >
            <Icon name="isolate" size={15} />
          </button>
        {/if}
        <DisplayMenu />
        {#if moving}
          <span class="div"></span>
          {#each MODES as m (m.id)}
            <button class="icon" class:on={app.transformMode === m.id} aria-pressed={app.transformMode === m.id} onclick={() => setTransformMode(m.id)} title="{m.label} the selected prop ({m.key})" aria-label={m.label}>
              <Icon name={m.id} size={15} />
            </button>
          {/each}
          <GizmoOptions />
        {/if}
        <span class="div"></span>
        <button
          class="icon"
          onclick={() => void play.start()}
          title="Play, full screen: walk about the scene in first person, put the ship down ahead (B) and fly it (P). Escape stops"
          aria-label="Play"
        >
          <Icon name="gamepad" size={15} />
        </button>
      </div>
      {#if shaderNote}
        <span class="phase shaders" class:blocking={shaderNote.blocking} role="status" title={shaderNote.title}>
          <span class="pulse"></span>{shaderNote.label}<span class="count">{shaderNote.detail}</span>
        </span>
      {/if}
      {#if reduced}
        <span class="phase reduced" role="status" title="To fit GPU memory: {reduced.text}. All of it comes back by itself when there is room.">Reduced</span>
      {/if}
      {#if pastMemory !== null}
        <span class="phase reduced" role="status" title="{pastMemory} GB of the scene is in system memory, because it doesn't fit on the GPU. The picture is the same and rendering is slower. Removing or hiding something helps.">Past GPU memory</span>
      {/if}
      <!-- a build holds the view: the still isn't refining meanwhile, whatever it was doing before -->
      {#if !shaderNote?.blocking && native.rtxPhase === 'preparing'}
        {@const t = native.rtxTextures}
        <span
          class="phase"
          role="status"
          style:--progress={t && t.total > 0 ? `${(100 * (t.total - t.left)) / t.total}%` : '0%'}
          title="Textures this scene uses for the first time are being prepared for the GPU (once: then they are cached). The still begins when they are all in, so it isn't restarted for each one"
          ><span class="pulse"></span>Preparing textures{#if t}<span class="count">{t.left} left</span>{/if}</span
        >
      {/if}
      {#if !shaderNote?.blocking && (native.rtxPhase === 'refining' || native.rtxPhase === 'done')}
        {@const count = native.rtxSamples}
        {@const done = native.rtxPhase === 'done'}
        <span
          class="phase"
          class:done
          role="status"
          style:--progress={count && count.max > 0 ? `${Math.min(100, (100 * count.done) / count.max)}%` : '0%'}
          title={done
            ? 'The still is as refined as the Render tab asks; anything that changes the view starts again'
            : 'The view is still: the path tracer is refining it (Render tab, Refine when still). Samples per pixel so far, of the Refine samples'}
          ><span class="pulse"></span>{done ? 'Refined' : 'Refining'}{#if count}<span class="count"
              >{done ? `${count.done} samples` : `${count.done} / ${count.max}`}</span
            >{/if}</span
        >
      {/if}
    </div>
  {/if}
  {#if native.base && native.rendererOutdated}
    <div class="center">
      <div class="card">
        <span class="card-icon warn"><Icon name="warn" size={22} /></span>
        <p class="title">The renderer is older than this app</p>
        <p class="muted">It speaks protocol {native.protocol}; the app needs {PROTOCOL}. Close the app, run <b>pnpm renderer:build</b> and start it again.</p>
      </div>
    </div>
  {/if}
  {#if dragging}
    <div class="drop"><Icon name="download" size={28} /><span>Drop to open</span></div>
  {/if}
  {#if message === 'starting'}
    <div class="msg"><span class="spinner"></span>Starting the renderer</div>
  {:else if message === 'busy'}
    <div class="msg"><span class="spinner"></span>{loading ?? app.busy}</div>
  {:else if message === 'error'}
    <div class="msg error">
      <Icon name="error" size={15} />
      <span class="err-text">{native.error ?? 'The renderer stopped answering'}</span>
      {#if !native.base || native.hung}<button onpointerdown={(e) => e.stopPropagation()} onclick={() => native.restart()}>Restart the renderer</button>{/if}
    </div>
  {:else if message === 'connecting'}
    {#if presentUnavailable}
      <div class="msg error"><Icon name="error" size={15} /><span class="err-text">This window can't show the view: {presentUnavailable}</span></div>
    {:else}
      <div class="msg" title={presentTrouble ? `Trying again: ${presentTrouble}` : 'Waiting for the renderer to present into the window'}>
        <span class="spinner"></span>Connecting the view{#if presentTrouble}<span class="trouble">{presentTrouble}</span>{/if}
      </div>
    {/if}
  {/if}
</div>

<style>
  .host {
    position: relative;
    width: 100%;
    height: 100%;
    overflow: hidden;
    background: radial-gradient(ellipse at 50% 40%, #1e1e1e, #101010 75%);
    touch-action: none;
  }

  :global(html.native-present) .host {
    background: transparent;
  }

  /* ---- the bar over the image's top left */

  .overlay {
    position: absolute;
    left: 10px;
    top: 10px;
    display: flex;
    gap: 8px;
    align-items: center;
    cursor: default;
  }

  .bar {
    display: flex;
    align-items: center;
    gap: 2px;
    padding: 3px;
    background: var(--glass);
    border: 1px solid var(--glass-line);
    border-radius: calc(var(--radius) + 3px);
    backdrop-filter: blur(10px);
  }

  .cam-icon {
    display: inline-flex;
    padding-left: 6px;
    color: var(--muted);
  }

  .cam {
    max-width: 200px;
    min-height: 26px;
    padding: 2px 22px 2px 6px;
    background-color: transparent;
    border-color: transparent;
    font-size: 12px;
  }

  .aspect {
    max-width: 84px;
  }

  /* the frame: fitted, bars around the picture; as a guide, its outline over a dimmed rest */
  .gate {
    position: absolute;
    pointer-events: none;
    box-shadow: 0 0 0 100vmax rgb(0 0 0 / 0.45);
    outline: 1px solid rgb(255 255 255 / 0.55);
  }

  .gate.fitted {
    box-shadow: 0 0 0 100vmax #101010;
    outline: none;
  }

  .wipe {
    position: absolute;
    width: 0;
    border-left: 1px solid rgb(255 255 255 / 0.85);
    box-shadow: 0 0 0 0.5px rgb(0 0 0 / 0.6);
    pointer-events: none;
  }

  .wipe-handle {
    position: absolute;
    top: 50%;
    left: 0;
    transform: translate(-50%, -50%);
    display: flex;
    align-items: center;
    padding: 6px 2px;
    border-radius: 12px;
    background: rgb(20 20 20 / 0.8);
    color: #fff;
    cursor: ew-resize;
    pointer-events: auto;
    touch-action: none;
  }

  .wipe-end {
    position: absolute;
    top: 8px;
    left: 0;
    transform: translateX(-50%);
    display: flex;
    padding: 3px;
    border: none;
    border-radius: 50%;
    background: rgb(20 20 20 / 0.8);
    color: #fff;
    cursor: pointer;
    pointer-events: auto;
  }

  .wipe-label {
    position: absolute;
    bottom: 6px;
    font-size: 11px;
    color: rgb(255 255 255 / 0.75);
    text-shadow: 0 0 3px rgb(0 0 0 / 0.8);
    white-space: nowrap;
  }

  .wipe-label.kept {
    right: 6px;
  }

  .wipe-label.live {
    left: 6px;
  }

  .gate-label {
    position: absolute;
    right: 6px;
    bottom: 4px;
    font-size: 11px;
    color: rgb(255 255 255 / 0.7);
  }

  .cam:hover:not(:disabled) {
    background-color: rgb(255 255 255 / 0.07);
    border-color: transparent;
  }

  /* a gap between the bar's groups, not a rule */
  .div {
    width: 6px;
  }

  .bar button {
    background: transparent;
    border-color: transparent;
    color: var(--muted);
  }

  .bar button:hover:not(:disabled) {
    background: rgb(255 255 255 / 0.08);
    color: var(--text);
  }

  .bar button.on {
    background: rgb(255 255 255 / 0.12);
    color: var(--accent);
  }

  /* the Views and Display buttons are their own components' (Menu, Dropdown): drawn as the bar's */
  .bar :global(:is(.menu-host, .dropdown-host) > button) {
    gap: 3px;
    min-height: 26px;
    padding: 2px 7px;
    color: var(--muted);
    font-size: 12px;
  }

  .bar :global(:is(.menu-host, .dropdown-host) > button:hover:not(:disabled)),
  .bar :global(:is(.menu-host, .dropdown-host) > button.active) {
    background: rgb(255 255 255 / 0.08);
    color: var(--text);
  }

  .phase {
    display: inline-flex;
    align-items: center;
    gap: 7px;
    height: 28px;
    padding: 0 11px 0 10px;
    border-radius: 14px;
    font-size: 11.5px;
    font-weight: 500;
    color: var(--text);
    background: var(--glass);
    border: 1px solid var(--glass-line);
    backdrop-filter: blur(10px);
    position: relative;
    overflow: hidden;
  }

  /* how far the refining still is: a bar along the badge's foot */
  .phase::after {
    content: '';
    position: absolute;
    left: 0;
    bottom: 0;
    height: 2px;
    width: var(--progress, 0%);
    background: var(--accent);
    transition: width 0.25s linear;
  }

  .phase.done::after,
  .phase.reduced::after {
    display: none;
  }

  .phase.reduced {
    color: var(--accent-text);
  }

  .count {
    color: var(--muted);
    font-variant-numeric: tabular-nums;
  }

  .pulse {
    width: 7px;
    height: 7px;
    border-radius: 50%;
    background: var(--accent);
    animation: pulse 1.2s ease-in-out infinite;
  }

  .phase.done .pulse {
    background: var(--ok);
    animation: none;
  }

  .phase.shaders::after {
    display: none;
  }

  .phase.shaders .pulse {
    background: var(--muted);
  }

  .phase.shaders.blocking .pulse {
    background: var(--warn);
  }

  @keyframes pulse {
    50% {
      opacity: 0.3;
    }
  }

  /* ---- the middle: the renderer that needs a rebuild */

  .center {
    position: absolute;
    inset: 0;
    display: grid;
    place-items: center;
    pointer-events: none;
  }

  .card {
    display: grid;
    justify-items: center;
    gap: 2px;
    max-width: 380px;
    padding: 26px 30px 22px;
    text-align: center;
    background: var(--glass);
    border: 1px solid var(--glass-line);
    border-radius: 14px;
    box-shadow: var(--shadow-2);
    backdrop-filter: blur(12px);
    animation: rise-in 0.25s var(--ease);
  }

  .card p {
    margin: 2px 0;
  }

  .card-icon {
    display: grid;
    place-items: center;
    width: 46px;
    height: 46px;
    margin-bottom: 10px;
    border-radius: 12px;
    color: var(--accent);
    background: var(--accent-soft);
  }

  .card-icon.warn {
    color: var(--warn);
    background: color-mix(in srgb, var(--warn) 12%, transparent);
  }

  .title {
    font-size: 15px;
    font-weight: 600;
  }

  /* ---- a drag over the window, and the status at the bottom left */

  .drop {
    position: absolute;
    inset: 12px;
    display: grid;
    place-content: center;
    justify-items: center;
    gap: 10px;
    border: 2px dashed var(--accent);
    border-radius: 14px;
    background: color-mix(in srgb, var(--accent) 8%, transparent);
    color: var(--text);
    font-size: 15px;
    font-weight: 500;
    pointer-events: none;
  }

  .drop :global(.icon) {
    color: var(--accent);
  }

  .msg {
    position: absolute;
    left: 12px;
    bottom: 12px;
    display: flex;
    align-items: center;
    gap: 9px;
    padding: 7px 12px;
    border-radius: var(--radius-lg);
    background: var(--glass);
    border: 1px solid var(--glass-line);
    backdrop-filter: blur(10px);
    color: var(--text);
    font-size: 12px;
  }

  .msg.error {
    align-items: flex-start;
    max-width: 70%;
    color: var(--text);
    border-color: color-mix(in srgb, var(--error) 40%, transparent);
    /* the renderer's log path, to copy */
    user-select: text;
  }

  .msg.error :global(.icon) {
    color: var(--error);
    margin-top: 1px;
  }

  .err-text {
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }

  .trouble {
    color: var(--muted);
    overflow-wrap: anywhere;
  }

  .msg.error button {
    align-self: center;
  }
</style>
