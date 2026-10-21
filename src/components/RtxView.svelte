<script lang="ts">
  // Shows the native renderer's frame stream over the viewport and keeps the renderer in sync
  // with the app: viewport size, lighting and exposure, sun and floor, and model loads. Panel
  // edits reach it through the edit bus (lib/state/edits.ts) and RtxSync.
  import { onMount } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { edits } from '../lib/state/edits'
  import { rtx } from '../lib/rtx/rtx.svelte'

  let el = $state<HTMLDivElement | null>(null)

  onMount(() => {
    if (import.meta.env.DEV) (window as unknown as { __rtx: typeof rtx }).__rtx = rtx
    rtx.refresh()
    const measure = () => {
      if (el) rtx.resize(Math.max(1, el.clientWidth), Math.max(1, el.clientHeight))
    }
    const ro = new ResizeObserver(measure)
    ro.observe(el!)
    measure()
    return () => ro.disconnect()
  })

  // lighting, exposure and tone mapping follow the sidebar
  $effect(() => {
    JSON.stringify(app.lighting)
    JSON.stringify(app.raster)
    rtx.pushLook()
  })

  // the sun is a light node in the renderer's scene: colour, intensity, direction and size go live
  let sunKey: string | null = null
  $effect(() => {
    const L = app.lighting
    const key = [L.sunEnabled, L.sunIntensity, L.sunAzimuth, L.sunElevation, L.sunColor, L.sunShadowSoftness].join('|')
    if (sunKey !== null && key !== sunKey) edits.emit({ type: 'sun' })
    sunKey = key
  })

  let floorKey: boolean | null = null
  $effect(() => {
    const f = app.raster.floor
    if (floorKey !== null && f !== floorKey) edits.emit({ type: 'floor' })
    floorKey = f
  })

  // a newly loaded model replaces the RTX scene
  let lastModel: unknown = null
  $effect(() => {
    const m = app.model
    if (m !== lastModel) {
      lastModel = m
      if (rtx.running) rtx.reloadScene()
    }
  })
</script>

<div class="host" bind:this={el}>
  {#if rtx.streamUrl}
    <img class="frame" src={rtx.streamUrl} alt="" draggable="false" />
  {/if}
  {#if rtx.busy}
    <div class="msg"><span class="spinner"></span>{rtx.busy}</div>
  {/if}
</div>

<style>
  .host {
    position: absolute;
    inset: 0;
    pointer-events: none;
  }

  .frame {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    display: block;
    background: #101215;
    user-select: none;
  }

  .msg {
    position: absolute;
    left: 50%;
    top: 50%;
    transform: translate(-50%, -50%);
    display: flex;
    gap: 10px;
    align-items: center;
    padding: 10px 16px;
    background: rgb(20 22 26 / 0.92);
    border: 1px solid var(--line);
    border-radius: 999px;
  }

  .spinner {
    width: 14px;
    height: 14px;
    border: 2px solid var(--line);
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
