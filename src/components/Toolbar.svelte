<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import { openDialog, saveScreenshot, saveRtxImage, saveScene, openSceneDialog } from '../lib/actions'
  import { inTauri } from '../lib/ipc'
  import { rtx } from '../lib/rtx/rtx.svelte'
  import { native } from '../lib/state/native.svelte'
  import type { ViewName } from '../lib/viewer/view'

  // the native scene's renderer: its rasterizer or its path tracer
  const nativeMode = $derived((native.topics.render as { mode?: string } | undefined)?.mode ?? 'raster')
  function pickNative(mode: 'raster' | 'rtx') {
    native.cmd('render.mode', { mode }).catch((e) => app.notify(String(e), 'error'))
  }

  // switching engines: the native renderer stops when the WebGPU viewer comes back, and the
  // WebGPU viewer's RTX bridge stops when the native one takes over (both use the renderer exe)
  async function toggleNative() {
    const on = !app.settings.nativeViewport
    if (on && rtx.running) await rtx.toggle()
    if (!on) await native.stop()
    app.updateSettings({ nativeViewport: on })
  }

  function frame() {
    if (app.settings.nativeViewport) native.cmd('camera.frame').catch(() => {})
    else app.viewer?.fitCamera()
  }

  // While the RTX renderer covers the viewport, "Save image" saves its full-quality frame.
  function saveImage() {
    return rtx.running ? saveRtxImage() : saveScreenshot()
  }

  // The three renderers are one choice: picking a web renderer while RTX runs exits RTX first.
  async function pickRenderer(mode: 'raster' | 'pathtrace' | 'rtx') {
    if (mode === 'rtx') {
      if (!rtx.running) await rtx.toggle()
      return
    }
    if (rtx.running) await rtx.toggle()
    app.setMode(mode)
  }

  // number row or numpad, Blender style; Ctrl looks from the opposite side
  const VIEW_KEYS: Record<string, [ViewName, ViewName]> = {
    '1': ['front', 'back'],
    '3': ['right', 'left'],
    '7': ['top', 'bottom'],
  }

  function onKey(e: KeyboardEvent) {
    if (e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement || e.target instanceof HTMLTextAreaElement) return
    // the export dialog and the library own the keyboard while open
    if (app.exportOpen || app.libraryOpen) {
      if (e.key === 'Escape' && app.libraryOpen) app.libraryOpen = false
      return
    }
    const ctrl = e.ctrlKey || e.metaKey
    const digit = /^(?:Digit|Numpad)([0-9])$/.exec(e.code)?.[1]
    if (e.key === 'o' && ctrl) {
      e.preventDefault()
      openDialog()
    } else if (e.key.toLowerCase() === 's' && ctrl && e.shiftKey) {
      e.preventDefault()
      if (app.model) saveScene()
    } else if (e.key === 's' && ctrl) {
      e.preventDefault()
      if (app.viewer) saveImage()
    } else if (e.key === 'e' && ctrl) {
      e.preventDefault()
      if (app.viewer) app.exportOpen = true
    } else if (digit && VIEW_KEYS[digit] && !e.altKey && !e.shiftKey) {
      e.preventDefault()
      const name = VIEW_KEYS[digit][ctrl ? 1 : 0]
      if (app.settings.nativeViewport) native.cmd('camera.view', { name }).catch(() => {})
      else app.viewer?.viewFrom(name)
    } else if (e.key.toLowerCase() === 'f' && !ctrl && app.settings.nativeViewport) {
      if (e.shiftKey) native.cmd('camera.frame', { selected: true }).catch(() => {})
      else frame()
    } else if (e.key.toLowerCase() === 'f' && !ctrl) {
      if (e.shiftKey) app.viewer?.frameSelection()
      else app.viewer?.fitCamera(undefined, true)
    } else if (e.key === 'g' && !ctrl) {
      app.setView({ grid: !app.settings.view.grid })
    } else if (e.key === 'p' && !ctrl) {
      app.setMode(app.mode === 'raster' ? 'pathtrace' : 'raster')
    } else if (e.key === 'Escape') {
      if (app.pickingFocus) app.cancelPickFocus()
      else app.select(null)
    }
  }
</script>

<svelte:window onkeydown={onKey} />

<header>
  <div class="brand">Figure Viewer</div>

  <button class="primary" onclick={openDialog} disabled={!!app.busy} title="Open a model or HDRI (Ctrl+O)">Open</button>

  {#if inTauri}
    <button onclick={() => (app.libraryOpen = !app.libraryOpen)} title="Browse installed packages, the DAZ library and samples, and install product archives">Library</button>
  {/if}

  <div class="sep"></div>

  {#if app.settings.nativeViewport}
    <div class="seg" role="group" aria-label="Renderer">
      <button class:on={nativeMode === 'raster'} onclick={() => pickNative('raster')} disabled={!native.base} title="Real-time preview, rasterized by the renderer">Real-time</button>
      <button class:on={nativeMode === 'rtx'} onclick={() => pickNative('rtx')} disabled={!native.base} title="Path traced by the renderer, with DLSS Ray Reconstruction">RTX</button>
    </div>
  {:else}
  <div class="seg" role="group" aria-label="Renderer">
    <button class:on={!rtx.running && app.mode === 'raster'} onclick={() => pickRenderer('raster')} disabled={!!rtx.busy} title="Real-time view (P toggles with the path tracer)">Real-time</button>
    <button class:on={!rtx.running && app.mode === 'pathtrace'} onclick={() => pickRenderer('pathtrace')} disabled={!app.viewer || !!rtx.busy} title="Progressive path tracing in the browser (P toggles)">Path trace</button>
    {#if inTauri}
      <button
        class:on={rtx.running}
        onclick={() => pickRenderer('rtx')}
        disabled={!app.viewer || !!rtx.busy}
        title={rtx.exe ? 'Native Vulkan path tracer with DLSS Ray Reconstruction' : 'Build native/vk_gltf_renderer first (see native/README.md)'}>RTX</button
      >
    {/if}
  </div>
  {/if}

  {#if inTauri}
    <button
      class:on={app.settings.nativeViewport}
      onclick={toggleNative}
      title="Native scene: the renderer loads, poses and draws the figure itself (the WebGPU viewer stays available to compare)">Native</button
    >
  {/if}

  {#if app.mode === 'pathtrace' && !rtx.running && !app.settings.nativeViewport}
    <button
      onclick={() => {
        app.ptPaused = !app.ptPaused
        if (app.viewer) app.viewer.ptPaused = app.ptPaused
      }}>{app.ptPaused ? 'Resume' : 'Pause'}</button
    >
  {/if}

  {#if rtx.running}
    <button onclick={() => rtx.reloadScene()} disabled={!!rtx.busy} title="Export and reload the whole scene (edits are mirrored live; use this after texture changes)">Reload RTX</button>
  {/if}

  <div class="sep"></div>

  <button onclick={frame} disabled={app.settings.nativeViewport ? !native.base : !app.model} title="Frame the model (F)">Frame</button>
  <button onclick={saveImage} disabled={!app.viewer} title="Save the current frame as PNG (Ctrl+S)">Save image</button>
  <button onclick={() => (app.exportOpen = true)} disabled={!app.viewer} title="Render an image at any resolution, or export the model as GLB (Ctrl+E)">Export…</button>

  {#if inTauri}
    <div class="sep"></div>
    <button onclick={saveScene} disabled={!app.model || !!app.busy} title="Save the model, what it wears, dials, pose, edits, lighting, camera and render mode as a scene file (Ctrl+Shift+S)">Save scene…</button>
    <button onclick={openSceneDialog} disabled={!app.viewer || !!app.busy} title="Open a scene file saved by Figure Viewer (.fvscene); Open and drag-drop take them too">Load scene…</button>
  {/if}

  <div class="grow"></div>
  {#if app.model}
    <span class="muted model" title={app.model.name}>{app.model.name}</span>
  {/if}
  <span class="muted adapter" title={app.adapter}>{app.adapter}</span>
</header>

<style>
  header {
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 6px 10px;
    background: var(--panel);
    border-bottom: 1px solid var(--line);
    min-width: 0;
  }

  .brand {
    font-weight: 600;
    margin-right: 8px;
    letter-spacing: 0.02em;
  }

  .sep {
    width: 1px;
    height: 20px;
    background: var(--line);
    margin: 0 4px;
  }

  .grow {
    flex: 1;
  }

  .seg {
    display: flex;
  }

  .seg button {
    border-radius: 0;
  }

  .seg button:first-child {
    border-radius: var(--radius) 0 0 var(--radius);
  }

  .seg button:last-child {
    border-radius: 0 var(--radius) var(--radius) 0;
  }

  .seg button + button {
    margin-left: -1px;
  }

  .seg button.on {
    background: var(--accent-2);
    border-color: var(--accent-2);
    color: white;
  }

  .model,
  .adapter {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    max-width: 280px;
    font-size: 12px;
  }
</style>
