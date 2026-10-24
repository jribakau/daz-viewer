<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import { ask } from '@tauri-apps/plugin-dialog'
  import { openDialog, saveScreenshot, saveScene, openSceneDialog } from '../lib/actions'
  import { native } from '../lib/state/native.svelte'
  import { duplicateSelected, lookThrough, nextCamera, removeSelected, setTransformMode } from '../lib/native/sceneActions'
  import type { ViewName } from '../lib/options'
  import { splitPath } from '../lib/ipc'
  import { trapFocus } from '../lib/trapFocus'
  import { redo, undo, undoHistory } from '../lib/undo/history.svelte'

  // the renderer's two views: its rasterizer or its path tracer
  const mode = $derived((native.topics.render as { mode?: string } | undefined)?.mode ?? 'raster')
  const hasScene = $derived(native.props.length > 0)
  // a load or a wear is running in the renderer: clearing, saving or replacing the scene waits for it
  const working = $derived(!!app.busy || !!native.runningJob)
  // the scene's file once it has one, else what is in it
  const sceneName = $derived.by(() => {
    const props = native.props
    if (!props.length) return ''
    if (app.scenePath) return splitPath(app.scenePath).name
    return props.length === 1 ? props[0].name : `${props.length} props`
  })

  async function newScene() {
    const unsaved = native.unsaved ? ' It has changes that were not saved.' : ''
    if (native.props.length && !(await ask(`Remove everything from the scene?${unsaved}`, { title: 'New scene', kind: 'warning', okLabel: 'Clear' }))) return
    native.cmd('scene.clear').then(
      () => (app.scenePath = null),
      (e) => app.notify(String(e), 'error'),
    )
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

  /** What a key press is, as the shortcuts read it. */
  interface Press {
    e: KeyboardEvent
    /** the key lowercased, so Caps Lock does not turn the letters off */
    k: string
    ctrl: boolean
    /** a number-row or numpad digit */
    digit: string | undefined
  }
  interface Shortcut {
    keys: string
    does: string
    /** Absent for a gesture listed with the keys but handled elsewhere (the viewport's double click). */
    match?: (p: Press) => boolean
    run?: (p: Press) => void
  }

  // the move, rotate and scale gizmo shows on a selected prop outside the Pose and Material tabs
  const gizmo = () => !!native.selectedProp && app.tab !== 'pose' && app.tab !== 'material'
  const plain = (p: Press) => !p.ctrl && !p.e.altKey

  /** Every shortcut, in the order they are tried; the list under ? reads the same table. */
  const SHORTCUTS: Shortcut[] = [
    { keys: 'Ctrl+Z', does: 'Undo', match: (p) => p.k === 'z' && p.ctrl && !p.e.shiftKey, run: () => void undo() },
    { keys: 'Ctrl+Shift+Z or Ctrl+Y', does: 'Redo', match: (p) => p.ctrl && ((p.k === 'z' && p.e.shiftKey) || p.k === 'y'), run: () => void redo() },
    { keys: 'Ctrl+O', does: 'Open a file into the scene', match: (p) => p.k === 'o' && p.ctrl, run: () => void openDialog() },
    {
      keys: 'Ctrl+Shift+S',
      does: 'Save the scene (into its own file once it has one)',
      match: (p) => p.k === 's' && p.ctrl && p.e.shiftKey,
      run: () => {
        if (hasScene && !working) void saveScene()
      },
    },
    {
      keys: 'Ctrl+S',
      does: 'Save the frame as an image',
      match: (p) => p.k === 's' && p.ctrl,
      run: () => {
        if (native.base) void saveScreenshot()
      },
    },
    {
      keys: 'Ctrl+E',
      does: 'Export an image or GLB',
      match: (p) => p.k === 'e' && p.ctrl,
      run: () => {
        if (native.base) app.exportOpen = true
      },
    },
    {
      keys: '1 · 3 · 7',
      does: 'Front, right, top view (Ctrl: back, left, bottom)',
      match: (p) => !!p.digit && !!VIEW_KEYS[p.digit] && !p.e.altKey && !p.e.shiftKey,
      run: (p) => void native.cmd('camera.view', { name: VIEW_KEYS[p.digit!][p.ctrl ? 1 : 0] }).catch(() => {}),
    },
    { keys: 'F', does: 'Frame the whole scene', match: (p) => p.k === 'f' && !p.ctrl && !p.e.shiftKey, run: () => frame() },
    { keys: 'Shift+F', does: 'Frame the selection', match: (p) => p.k === 'f' && !p.ctrl, run: () => void native.cmd('camera.frame', { selected: true }).catch(() => {}) },
    { keys: 'Double-click the view', does: 'Frame the selection, or the scene' },
    {
      keys: 'W · E · S',
      does: 'Move, rotate, scale the selected prop',
      match: (p) => plain(p) && gizmo() && ['w', 'e', 's'].includes(p.k),
      run: (p) => setTransformMode(p.k === 'w' ? 'move' : p.k === 'e' ? 'rotate' : 'scale'),
    },
    {
      keys: 'Ctrl+D',
      does: 'Duplicate the selected prop',
      match: (p) => p.k === 'd' && p.ctrl && !!native.selectedProp,
      run: () => {
        if (!app.duplicating) void duplicateSelected()
      },
    },
    // Delete only: Backspace is too easy to press while thinking of a text field
    { keys: 'Delete', does: 'Remove the selected prop', match: (p) => p.e.key === 'Delete' && !p.ctrl && !!native.selectedProp, run: () => void removeSelected() },
    { keys: 'Esc', does: 'Select nothing', match: (p) => p.e.key === 'Escape', run: () => void native.cmd('select', { prop: null }, { touch: false }).catch(() => {}) },
    { keys: '0', does: 'Look through the next camera', match: (p) => p.e.code === 'Numpad0' || (p.digit === '0' && !p.ctrl), run: () => void nextCamera() },
    { keys: 'Numpad 5', does: 'Back to the free view', match: (p) => p.e.code === 'Numpad5' && !!native.viewCamera, run: () => void lookThrough(null) },
    { keys: 'R', does: 'Switch between Real-time and RTX', match: (p) => p.k === 'r' && plain(p) && !!native.base, run: () => pick(mode === 'rtx' ? 'raster' : 'rtx') },
    { keys: 'G', does: 'Show or hide the grid', match: (p) => p.k === 'g' && plain(p), run: () => app.setView({ grid: !app.settings.view.grid }) },
    { keys: '? or F1', does: 'This list', match: (p) => p.e.key === '?' || p.e.key === 'F1', run: () => (keysOpen = !keysOpen) },
  ]

  let keysOpen = $state(false)

  function onKey(e: KeyboardEvent) {
    if (e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement || e.target instanceof HTMLTextAreaElement) return
    // the export dialog and the library own the keyboard while open
    if (app.exportOpen || app.libraryOpen) {
      if (e.key === 'Escape' && app.libraryOpen) app.libraryOpen = false
      return
    }
    // the list of shortcuts closes on Escape, ? or F1 and passes nothing else on
    if (keysOpen) {
      if (e.key === 'Escape' || e.key === '?' || e.key === 'F1') {
        e.preventDefault()
        keysOpen = false
      }
      return
    }
    const press: Press = { e, k: e.key.toLowerCase(), ctrl: e.ctrlKey || e.metaKey, digit: /^(?:Digit|Numpad)([0-9])$/.exec(e.code)?.[1] }
    const hit = SHORTCUTS.find((s) => s.match?.(press))
    if (!hit) return
    e.preventDefault()
    hit.run?.(press)
  }
</script>

<svelte:window onkeydown={onKey} />

<header>
  <div class="brand">Figure Viewer</div>

  <button onclick={newScene} disabled={!native.base || working} title="Start an empty scene">New</button>
  <div class="seg history" role="group" aria-label="History">
    <button onclick={() => void undo()} disabled={!undoHistory.undo} title={undoHistory.undo ? `Undo ${undoHistory.undo} (Ctrl+Z)` : 'Nothing to undo'} aria-label="Undo">↶</button>
    <button onclick={() => void redo()} disabled={!undoHistory.redo} title={undoHistory.redo ? `Redo ${undoHistory.redo} (Ctrl+Shift+Z)` : 'Nothing to redo'} aria-label="Redo">↷</button>
  </div>
  <button class="primary" onclick={openDialog} disabled={!!app.busy} title="Add figures and models to the scene, or open an HDRI or scene file (Ctrl+O)">Open</button>

  <button onclick={() => (app.libraryOpen = !app.libraryOpen)} title="Browse installed packages, the DAZ library and samples, and install product archives">Library</button>

  <div class="sep"></div>

  <div class="seg" role="group" aria-label="Renderer">
    <button class:on={mode === 'raster'} aria-pressed={mode === 'raster'} onclick={() => pick('raster')} disabled={!native.base} title="Real-time preview, rasterized (R toggles)">Real-time</button>
    <button class:on={mode === 'rtx'} aria-pressed={mode === 'rtx'} onclick={() => pick('rtx')} disabled={!native.base} title="Path traced, with DLSS Ray Reconstruction while the view moves (R toggles)">RTX</button>
  </div>

  <div class="sep"></div>

  <button onclick={frame} disabled={!native.base} title="Frame the whole scene (F; Shift+F the selection)">Frame</button>
  <button onclick={saveScreenshot} disabled={!native.base} title="Save the current frame as PNG (Ctrl+S)">Save image</button>
  <button onclick={() => (app.exportOpen = true)} disabled={!native.base} title="Render an image at any resolution, or export the model as GLB (Ctrl+E)">Export…</button>

  <div class="sep"></div>
  <button onclick={() => saveScene({ as: true })} disabled={!hasScene || working} title="Save every prop, what the figures wear, dials, poses, edits, cameras, lights, lighting and render mode as a scene file. Ctrl+Shift+S saves again into the same file">Save scene…</button>
  <button onclick={openSceneDialog} disabled={!native.base || working} title="Open a scene file saved by Figure Viewer (.fvscene); Open and drag-drop take them too">Load scene…</button>

  <div class="grow"></div>
  {#if sceneName}
    <span class="muted model" title={`${app.scenePath ?? sceneName}${native.unsaved ? ' (not saved)' : ''}`}>{sceneName}{#if native.unsaved}<b class="unsaved" aria-label="not saved"> •</b>{/if}</span>
  {/if}
  <button class="ghost keys" onclick={() => (keysOpen = !keysOpen)} title="Keyboard shortcuts (? or F1)" aria-label="Keyboard shortcuts">?</button>
</header>

{#if keysOpen}
  <div class="backdrop" role="presentation" onclick={(e) => e.target === e.currentTarget && (keysOpen = false)}>
    <div class="sheet" role="dialog" aria-modal="true" aria-label="Keyboard shortcuts" tabindex="-1" use:trapFocus>
      <div class="row">
        <h2>Keyboard shortcuts</h2>
        <div class="grow"></div>
        <button class="ghost" onclick={() => (keysOpen = false)} aria-label="Close">✕</button>
      </div>
      <dl>
        {#each SHORTCUTS as s (s.keys)}
          <dt><kbd>{s.keys}</kbd></dt>
          <dd>{s.does}</dd>
        {/each}
      </dl>
      <p class="muted small">The keys work while the focus is not in a text field. Orbit, pan and zoom with the mouse in the view; a click selects what is under it.</p>
    </div>
  </div>
{/if}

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


  .unsaved {
    color: var(--warn);
  }

  .history button {
    padding: 4px 9px;
  }

  .keys {
    padding: 4px 9px;
    font-weight: 600;
    color: var(--muted);
  }

  .backdrop {
    position: fixed;
    inset: 0;
    background: rgb(0 0 0 / 0.45);
    display: grid;
    place-items: center;
    z-index: 45;
  }

  .sheet {
    width: min(560px, 94vw);
    max-height: 86vh;
    overflow: auto;
    padding: 12px 16px 14px;
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: 10px;
    box-shadow: 0 20px 60px rgb(0 0 0 / 0.5);
  }

  .sheet:focus {
    outline: none;
  }

  .sheet h2 {
    font-size: 15px;
    margin: 0;
  }

  dl {
    display: grid;
    grid-template-columns: max-content 1fr;
    gap: 6px 14px;
    margin: 12px 0 8px;
  }

  dt,
  dd {
    margin: 0;
  }

  kbd {
    font: inherit;
    font-size: 12px;
    padding: 1px 6px;
    border: 1px solid var(--line);
    border-bottom-width: 2px;
    border-radius: 4px;
    background: var(--panel-2);
    white-space: nowrap;
  }

  .small {
    font-size: 11px;
    margin: 0;
  }

  .model {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    max-width: 280px;
    font-size: 12px;
  }
</style>
