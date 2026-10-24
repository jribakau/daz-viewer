<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import { ask } from '@tauri-apps/plugin-dialog'
  import { openDialog, saveScreenshot, saveScene, openSceneDialog } from '../lib/actions'
  import { native } from '../lib/state/native.svelte'
  import { duplicateSelected, lookThrough, nextCamera, removeSelected, setTransformMode } from '../lib/native/sceneActions'
  import type { ViewName } from '../lib/options'

  // the renderer's two views: its rasterizer or its path tracer
  const mode = $derived((native.topics.render as { mode?: string } | undefined)?.mode ?? 'raster')
  const hasScene = $derived(native.props.length > 0)
  const sceneName = $derived.by(() => {
    const props = native.props
    if (!props.length) return ''
    return props.length === 1 ? props[0].name : `${props.length} props`
  })

  async function newScene() {
    if (native.props.length && !(await ask('Remove everything from the scene?', { title: 'New scene', kind: 'warning', okLabel: 'Clear' }))) return
    native.cmd('scene.clear').catch((e) => app.notify(String(e), 'error'))
  }

  function pick(m: 'raster' | 'rtx') {
    native.setMode(m).catch((e) => app.notify(String(e), 'error'))
  }

  function frame() {
    native.cmd('camera.frame').catch(() => {})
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
      if (hasScene) saveScene()
    } else if (e.key === 's' && ctrl) {
      e.preventDefault()
      if (native.base) saveScreenshot()
    } else if (e.key === 'e' && ctrl) {
      e.preventDefault()
      if (native.base) app.exportOpen = true
    } else if (digit && VIEW_KEYS[digit] && !e.altKey && !e.shiftKey) {
      e.preventDefault()
      native.cmd('camera.view', { name: VIEW_KEYS[digit][ctrl ? 1 : 0] }).catch(() => {})
    } else if (e.key.toLowerCase() === 'f' && !ctrl) {
      if (e.shiftKey) native.cmd('camera.frame', { selected: true }).catch(() => {})
      else frame()
    } else if (e.key === 'g' && !ctrl) {
      app.setView({ grid: !app.settings.view.grid })
    } else if (e.key === 'r' && !ctrl && native.base) {
      pick(mode === 'rtx' ? 'raster' : 'rtx')
    } else if ((e.key === 'Delete' || e.key === 'Backspace') && !ctrl && native.selectedProp) {
      e.preventDefault()
      void removeSelected()
    } else if (e.key.toLowerCase() === 'd' && ctrl && native.selectedProp) {
      e.preventDefault()
      void duplicateSelected()
    } else if (!ctrl && !e.altKey && (e.key === 'w' || e.key === 'e' || e.key === 's')) {
      // the gizmo on a selected prop: move, rotate, scale
      setTransformMode(e.key === 'w' ? 'move' : e.key === 'e' ? 'rotate' : 'scale')
    } else if (e.code === 'Numpad0' || (digit === '0' && !ctrl)) {
      e.preventDefault()
      void nextCamera()
    } else if (e.code === 'Numpad5' && native.viewCamera) {
      void lookThrough(null)
    } else if (e.key === 'Escape') {
      native.cmd('select', { prop: null }, { touch: false }).catch(() => {})
    }
  }
</script>

<svelte:window onkeydown={onKey} />

<header>
  <div class="brand">Figure Viewer</div>

  <button onclick={newScene} disabled={!native.base || !!app.busy} title="Start an empty scene">New</button>
  <button class="primary" onclick={openDialog} disabled={!!app.busy} title="Add figures and models to the scene, or open an HDRI or scene file (Ctrl+O)">Open</button>

  <button onclick={() => (app.libraryOpen = !app.libraryOpen)} title="Browse installed packages, the DAZ library and samples, and install product archives">Library</button>

  <div class="sep"></div>

  <div class="seg" role="group" aria-label="Renderer">
    <button class:on={mode === 'raster'} onclick={() => pick('raster')} disabled={!native.base} title="Real-time preview, rasterized (R toggles)">Real-time</button>
    <button class:on={mode === 'rtx'} onclick={() => pick('rtx')} disabled={!native.base} title="Path traced, with DLSS Ray Reconstruction while the view moves (R toggles)">RTX</button>
  </div>

  <div class="sep"></div>

  <button onclick={frame} disabled={!native.base} title="Frame the whole scene (F; Shift+F the selection)">Frame</button>
  <button onclick={saveScreenshot} disabled={!native.base} title="Save the current frame as PNG (Ctrl+S)">Save image</button>
  <button onclick={() => (app.exportOpen = true)} disabled={!native.base} title="Render an image at any resolution, or export the model as GLB (Ctrl+E)">Export…</button>

  <div class="sep"></div>
  <button onclick={saveScene} disabled={!hasScene || !!app.busy} title="Save every prop, what the figures wear, dials, poses, edits, cameras, lights, lighting and render mode as a scene file (Ctrl+Shift+S)">Save scene…</button>
  <button onclick={openSceneDialog} disabled={!native.base || !!app.busy} title="Open a scene file saved by Figure Viewer (.fvscene); Open and drag-drop take them too">Load scene…</button>

  <div class="grow"></div>
  {#if sceneName}
    <span class="muted model" title={sceneName}>{sceneName}</span>
  {/if}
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

  .model {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    max-width: 280px;
    font-size: 12px;
  }
</style>
