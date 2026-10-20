<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import { openDialog, saveScreenshot, saveRtxImage } from '../lib/actions'
  import { inTauri } from '../lib/ipc'
  import { rtx } from '../lib/rtx/rtx.svelte'
  import type { ViewName } from '../lib/viewer/view'

  // While the RTX renderer covers the viewport, "Save image" saves its full-quality frame.
  function saveImage() {
    return rtx.running ? saveRtxImage() : saveScreenshot()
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
    } else if (e.key === 's' && ctrl) {
      e.preventDefault()
      if (app.viewer) saveImage()
    } else if (e.key === 'e' && ctrl) {
      e.preventDefault()
      if (app.viewer) app.exportOpen = true
    } else if (digit && VIEW_KEYS[digit] && !e.altKey && !e.shiftKey) {
      e.preventDefault()
      app.viewer?.viewFrom(VIEW_KEYS[digit][ctrl ? 1 : 0])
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

  <div class="seg" role="group" aria-label="Render mode">
    <button class:on={app.mode === 'raster'} onclick={() => app.setMode('raster')} title="Real-time raster (P toggles)">Real-time</button>
    <button class:on={app.mode === 'pathtrace'} onclick={() => app.setMode('pathtrace')} disabled={!app.viewer} title="Progressive path tracing (P toggles)">Path trace</button>
  </div>

  {#if app.mode === 'pathtrace'}
    <button
      onclick={() => {
        app.ptPaused = !app.ptPaused
        if (app.viewer) app.viewer.ptPaused = app.ptPaused
      }}>{app.ptPaused ? 'Resume' : 'Pause'}</button
    >
  {/if}

  {#if inTauri}
    <button
      class:rtx-on={rtx.running}
      onclick={() => rtx.toggle()}
      disabled={!app.viewer || !!rtx.busy}
      title={rtx.exe ? 'Native Vulkan path tracer with DLSS Ray Reconstruction' : 'Build native/vk_gltf_renderer first (see native/README.md)'}
      >{rtx.running ? 'Exit RTX' : 'RTX'}</button
    >
    {#if rtx.running}
      <button onclick={() => rtx.reloadScene()} disabled={!!rtx.busy} title="Export and reload the whole scene (edits are mirrored live; use this after texture changes)">Reload RTX</button>
    {/if}
  {/if}

  <button onclick={() => app.viewer?.fitCamera()} disabled={!app.model} title="Frame the model (F)">Frame</button>
  <button onclick={saveImage} disabled={!app.viewer} title="Save the current frame as PNG (Ctrl+S)">Save image</button>
  <button onclick={() => (app.exportOpen = true)} disabled={!app.viewer} title="Render an image at any resolution, or export the model as GLB (Ctrl+E)">Export…</button>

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
    margin-left: -1px;
  }

  button.rtx-on {
    background: #76b900;
    border-color: #76b900;
    color: #0b0d0f;
    font-weight: 600;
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
