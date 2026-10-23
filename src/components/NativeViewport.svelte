<script lang="ts">
  // The viewport of the native scene: the renderer's frame stream, with the pointer and wheel
  // forwarded to it (it owns the camera). Sizes and positions are in device pixels, as it renders.
  import { onMount } from 'svelte'
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { discoverSamples } from '../lib/actions'
  import ViewGizmo from './ViewGizmo.svelte'

  let el = $state<HTMLDivElement | null>(null)
  const streamUrl = $derived(native.base ? native.url('/stream') : null)
  const loading = $derived.by(() => {
    const jobs = native.topics.jobs as Record<string, { label?: string; state?: string }> | undefined
    return Object.values(jobs ?? {}).find((j) => j?.state === 'running')?.label ?? null
  })

  const dpr = () => window.devicePixelRatio || 1

  onMount(() => {
    let resizeTimer: ReturnType<typeof setTimeout> | undefined
    const measure = () => {
      if (!el) return
      const w = el.clientWidth * dpr()
      const h = el.clientHeight * dpr()
      if (!native.base) void native.start(w, h)
      else {
        clearTimeout(resizeTimer)
        resizeTimer = setTimeout(() => native.resize(w, h), 150)
      }
    }
    const ro = new ResizeObserver(measure)
    ro.observe(el!)
    measure()
    discoverSamples().catch(() => {})
    // not passive: the wheel zooms the view, not the page
    el!.addEventListener('wheel', wheel, { passive: false })
    return () => {
      ro.disconnect()
      clearTimeout(resizeTimer)
      el?.removeEventListener('wheel', wheel)
    }
  })

  function at(e: PointerEvent | WheelEvent) {
    const r = el!.getBoundingClientRect()
    return { x: (e.clientX - r.left) * dpr(), y: (e.clientY - r.top) * dpr(), shift: e.shiftKey, ctrl: e.ctrlKey, alt: e.altKey }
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
  ondblclick={() => native.cmd('camera.frame').catch(() => {})}
>
  {#if streamUrl}
    <img class="frame" src={streamUrl} alt="" draggable="false" />
  {/if}
  {#if native.base && app.settings.view.gizmo}
    <ViewGizmo onNative />
  {/if}
  {#if native.starting}
    <div class="msg"><span class="spinner"></span>Starting the renderer</div>
  {:else if loading}
    <div class="msg"><span class="spinner"></span>{loading}</div>
  {:else if native.error}
    <div class="msg error">{native.error}</div>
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
