<script lang="ts">
  import { onMount } from 'svelte'
  import { getCurrentWebview } from '@tauri-apps/api/webview'
  import { Viewer } from '../lib/viewer/Viewer'
  import { app } from '../lib/state/app.svelte'
  import { inTauri } from '../lib/ipc'
  import RtxView from './RtxView.svelte'
  import ViewGizmo from './ViewGizmo.svelte'
  import { rtx } from '../lib/rtx/rtx.svelte'
  import { loadDroppedPaths, loadDataTransfer, loadHdri, discoverSamples, loadFromUrl, loadHdriUrl, applyTextureBudget } from '../lib/actions'

  const gb = (b: number) => (b >= 2 ** 30 ? `${(b / 2 ** 30).toFixed(1)} GB` : `${Math.round(b / 2 ** 20)} MB`)

  let canvas = $state<HTMLCanvasElement | null>(null)
  let dragging = $state(false)

  onMount(() => {
    let viewer: Viewer | null = null
    let unlisten: (() => void) | null = null
    let cancelled = false

    Viewer.create(
      canvas!,
      {
        onFrame: (s) => {
          app.frame = s
        },
        onPathTrace: (s) => {
          app.pt = { ...s }
        },
        onBuilding: (b) => {
          app.building = b
        },
        onSelect: (m) => {
          app.selected = m
          if (m && app.tab === 'scene') app.bump()
        },
        onModeForced: (mode, reason) => {
          app.mode = mode
          app.pt = null
          app.notify(reason, 'info')
        },
        onDeviceLost: (msg) => {
          app.fatal = `${msg}. Reload the window (Ctrl+R) to recover.`
        },
      },
      {
        maxBounces: app.settings.ptMaxBounces,
        targetSamples: app.settings.ptTargetSamples,
        renderScale: app.settings.ptRenderScale,
        denoise: app.settings.ptDenoise,
      },
    )
      .then(async (v) => {
        if (cancelled) return v.dispose()
        viewer = v
        app.viewer = v
        app.adapter = v.adapterInfo
        v.setRaster({ ...app.raster })
        const { envName: _name, ...light } = app.lighting
        v.setLighting(light)
        v.setView(app.settings.view)
        // the turntable starts off each session; everything else is as it was left
        if (app.settings.camera.autoRotate) app.updateSettings({ camera: { ...app.settings.camera, autoRotate: false } })
        v.setCamera(app.settings.camera)
        await applyTextureBudget()
        if (inTauri) {
          if (app.settings.hdri) await loadHdri(app.settings.hdri)
          discoverSamples().catch(() => {})
        } else {
          // dev/test hooks: ?load=…&library=…&hdri=…&mode=pathtrace
          const q = new URLSearchParams(location.search)
          if (q.get('hdri')) await loadHdriUrl(q.get('hdri')!)
          if (q.get('load')) await loadFromUrl(q.get('load')!, q.get('library'))
          if (q.get('mode') === 'pathtrace') app.setMode('pathtrace')
        }
        if (import.meta.env.DEV) (window as unknown as { __app: typeof app }).__app = app
      })
      .catch((e) => {
        console.error(e)
        app.fatal = (e as Error).message ?? String(e)
      })

    if (inTauri) {
      getCurrentWebview()
        .onDragDropEvent((e) => {
          const p = e.payload
          if (p.type === 'enter' || p.type === 'over') dragging = true
          else if (p.type === 'leave') dragging = false
          else if (p.type === 'drop') {
            dragging = false
            loadDroppedPaths(p.paths)
          }
        })
        .then((u) => (cancelled ? u() : (unlisten = u)))
    }

    return () => {
      cancelled = true
      unlisten?.()
      viewer?.dispose()
      app.viewer = null
    }
  })

  function onDragOver(e: DragEvent) {
    if (inTauri) return
    e.preventDefault()
    dragging = true
  }

  function onDrop(e: DragEvent) {
    if (inTauri) return
    e.preventDefault()
    dragging = false
    if (e.dataTransfer) loadDataTransfer(e.dataTransfer)
  }

  const progress = $derived(app.pt && app.pt.target > 0 ? Math.min(1, app.pt.samples / app.pt.target) : 0)
</script>

<div
  class="viewport"
  role="application"
  ondragover={onDragOver}
  ondragleave={() => (dragging = false)}
  ondrop={onDrop}
>
  <canvas bind:this={canvas} class:pick={app.pickingFocus}></canvas>
  {#if inTauri}<RtxView />{/if}

  {#if !app.model && !app.busy && !app.fatal}
    <div class="hint">
      <p>Drop a model here or use <b>Open</b></p>
      <p class="muted">glTF / GLB · FBX (DAZ export) · OBJ · DAZ .duf · HDR / EXR environments</p>
    </div>
  {/if}

  {#if dragging}
    <div class="drop">Drop to load</div>
  {/if}

  {#if app.busy}
    <div class="busy"><span class="spinner"></span>{app.busy}</div>
  {/if}

  {#if app.building}
    <div class="busy"><span class="spinner"></span>Building path tracer scene</div>
  {/if}

  {#if app.mode === 'pathtrace' && app.pt}
    <div class="pt">
      <div class="pt-bar"><div style:width="{progress * 100}%"></div></div>
      <div class="row">
        <span>{app.pt.samples} / {app.pt.target} spp</span>
        <span class="muted">{app.pt.seconds.toFixed(1)} s</span>
        {#if app.pt.samplesPerSecond > 0}<span class="muted">{app.pt.samplesPerSecond.toFixed(0)} spp/s</span>{/if}
        {#if app.pt.denoising}<span class="tag">denoising</span>{/if}
        {#if app.pt.denoised}<span class="tag ok">denoised</span>{/if}
        {#if app.ptPaused}<span class="tag">paused</span>{/if}
      </div>
    </div>
  {/if}

  {#if app.viewer && app.settings.view.gizmo && !app.fatal}
    <ViewGizmo />
  {/if}

  {#if app.pickingFocus}
    <div class="busy">Click the model where it should be sharp · Esc cancels</div>
  {/if}

  {#if app.settings.view.stats}
    <div class="stats">
      {#if rtx.running}
        RTX · {!rtx.refining ? 'DLSS-RR' : app.settings.rtxRefineMode === 'dlss' ? `DLSS-RR · ${app.settings.rtxStillSamples} spp` : app.settings.rtxDenoise ? 'refining (OptiX)' : 'refining'}{#if rtx.stats} · {rtx.stats.fps.toFixed(0)} fps · {rtx.stats.width}×{rtx.stats.height}{/if}
      {:else if app.frame.idle}
        idle
      {:else}
        {app.frame.fps.toFixed(0)} fps{#if app.frame.gpuMs !== null} · GPU {app.frame.gpuMs.toFixed(1)} ms{/if} · CPU {app.frame.cpuMs.toFixed(1)} ms
      {/if}
      {#if app.model}· {app.model.stats.triangles.toLocaleString()} tris{/if}
      {#if app.frame.textures.resident}
        <br />textures {gb(app.frame.textures.resident)}{#if app.frame.textures.elsewhere}
          + {gb(app.frame.textures.elsewhere)} in other renderers{/if} / {gb(app.frame.textures.budget)}{#if app.frame.textures.loading}
          · loading {app.frame.textures.loading}{:else if app.frame.textures.below}
          · {app.frame.textures.below} below screen quality{/if}
      {/if}
    </div>
  {/if}

  {#if app.fatal}
    <div class="fatal">
      <h2>Renderer error</h2>
      <p>{app.fatal}</p>
      <p class="muted">This viewer needs WebGPU. On Windows it ships with the Microsoft Edge WebView2 Runtime; update it and your GPU driver, then restart.</p>
    </div>
  {/if}
</div>

<style>
  .viewport {
    position: relative;
    min-width: 0;
    min-height: 0;
    overflow: hidden;
    background: #101215;
  }

  canvas {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    display: block;
    outline: none;
  }

  canvas.pick {
    cursor: crosshair;
  }

  .hint {
    position: absolute;
    inset: 0;
    display: grid;
    place-content: center;
    text-align: center;
    pointer-events: none;
    font-size: 15px;
    gap: 2px;
  }

  .hint p {
    margin: 4px;
  }

  .drop {
    position: absolute;
    inset: 12px;
    border: 2px dashed var(--accent);
    border-radius: 12px;
    display: grid;
    place-content: center;
    font-size: 18px;
    background: rgb(77 163 255 / 0.08);
    pointer-events: none;
  }

  .busy {
    position: absolute;
    top: 14px;
    left: 50%;
    transform: translateX(-50%);
    display: flex;
    align-items: center;
    gap: 10px;
    padding: 8px 14px;
    background: rgb(20 22 26 / 0.92);
    border: 1px solid var(--line);
    border-radius: 999px;
    pointer-events: none;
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

  .pt {
    position: absolute;
    left: 12px;
    right: 12px;
    bottom: 12px;
    max-width: 520px;
    padding: 8px 10px;
    background: rgb(20 22 26 / 0.85);
    border: 1px solid var(--line);
    border-radius: var(--radius);
    display: grid;
    gap: 6px;
    font-variant-numeric: tabular-nums;
    pointer-events: none;
  }

  .pt-bar {
    height: 4px;
    background: var(--line);
    border-radius: 2px;
    overflow: hidden;
  }

  .pt-bar div {
    height: 100%;
    background: var(--accent);
    transition: width 0.3s;
  }

  .tag {
    padding: 0 6px;
    border-radius: 4px;
    background: var(--panel-2);
    color: var(--warn);
  }

  .tag.ok {
    color: var(--ok);
  }

  .stats {
    position: absolute;
    top: 8px;
    right: 10px;
    color: var(--muted);
    font-size: 11px;
    font-variant-numeric: tabular-nums;
    pointer-events: none;
    text-shadow: 0 1px 2px #000;
  }

  .fatal {
    position: absolute;
    inset: 0;
    display: grid;
    place-content: center;
    padding: 40px;
    text-align: center;
    background: #101215;
    max-width: none;
  }

  .fatal h2 {
    color: var(--error);
    margin: 0 0 8px;
  }

  .fatal p {
    max-width: 640px;
    margin: 6px auto;
  }
</style>
