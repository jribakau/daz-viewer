<script lang="ts">
  // The window's top bar: the File menu, undo and redo, the two ways in (Open and the Library), the
  // renderer switch in the middle, and at the right the scene's file, the command palette and
  // Export. Every action here is a command (commands.svelte.ts), so its label, shortcut and whether
  // it can run now are the menus', the palette's and the keyboard's too.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { splitPath } from '../lib/ipc'
  import { undoHistory } from '../lib/undo/history.svelte'
  import { canRun, commandById, runCommand } from '../lib/commands.svelte'
  import { renderMode, setRenderMode } from '../lib/native/sceneActions'
  import { formatBinding } from '../lib/ui/keys'
  import Icon from './ui/Icon.svelte'
  import Menu, { SEP, type MenuEntry } from './ui/Menu.svelte'

  const mode = $derived(renderMode())
  // the scene's file once it has one, else what is in it
  const sceneName = $derived.by(() => {
    const props = native.props
    if (!props.length) return ''
    if (app.scenePath) return splitPath(app.scenePath).name
    return props.length === 1 ? props[0].name : `${props.length} props`
  })

  /** A command as a menu item. */
  function item(id: string): MenuEntry {
    const c = commandById(id)!
    return { label: c.label, icon: c.icon, keys: c.keys?.[0] ? formatBinding(c.keys[0]) : undefined, disabled: !canRun(c), run: () => runCommand(c) }
  }
  const fileMenu = $derived<MenuEntry[]>([
    item('file.new'),
    item('file.open'),
    item('file.openScene'),
    SEP,
    item('file.save'),
    item('file.saveAs'),
    SEP,
    item('file.saveImage'),
    item('file.export'),
    SEP,
    item('file.library'),
    item('file.install'),
  ])

  const run = (id: string) => runCommand(commandById(id)!)
  const tip = (id: string, text: string) => {
    const k = commandById(id)?.keys?.[0]
    return k ? `${text} (${formatBinding(k)})` : text
  }
</script>

<header>
  <div class="start">
    <div class="brand" aria-label="Figure Viewer">
      <span class="mark"><Icon name="figure" size={15} stroke={2} /></span>
      <span class="name">Figure Viewer</span>
    </div>

    <Menu items={fileMenu} label="File" variant="ghost">
      {#snippet trigger()}File<Icon name="chevron-down" size={12} stroke={2.2} />{/snippet}
    </Menu>

    <div class="history" role="group" aria-label="History">
      <button class="ghost icon" onclick={() => run('edit.undo')} disabled={!undoHistory.undo} title={undoHistory.undo ? `Undo ${undoHistory.undo} (Ctrl+Z)` : 'Nothing to undo'} aria-label="Undo">
        <Icon name="undo" />
      </button>
      <button class="ghost icon" onclick={() => run('edit.redo')} disabled={!undoHistory.redo} title={undoHistory.redo ? `Redo ${undoHistory.redo} (Ctrl+Shift+Z)` : 'Nothing to redo'} aria-label="Redo">
        <Icon name="redo" />
      </button>
    </div>

    <span class="sep"></span>

    <button class="primary" onclick={() => run('file.open')} disabled={!!app.busy} title={tip('file.open', 'Add figures and models to the scene, or open an HDRI or scene file')}>
      <Icon name="plus" size={15} stroke={2.2} />Open
    </button>
    <button class:active={app.libraryOpen} onclick={() => (app.libraryOpen = !app.libraryOpen)} title={tip('file.library', 'Browse installed packages, the DAZ library and samples, and install product archives')}>
      <Icon name="library" size={15} />Library
    </button>
  </div>

  <div class="seg mode" role="group" aria-label="Renderer">
    <button class:on={mode === 'raster'} aria-pressed={mode === 'raster'} onclick={() => setRenderMode('raster')} disabled={!native.base} title="Real-time preview, rasterized (R toggles)">
      <Icon name="bolt" size={13} />Real-time
    </button>
    <button class:on={mode === 'rtx'} aria-pressed={mode === 'rtx'} onclick={() => setRenderMode('rtx')} disabled={!native.base} title="Path traced, with DLSS Ray Reconstruction while the view moves (R toggles)">
      <Icon name="sparkles" size={13} />RTX
    </button>
  </div>

  <div class="end">
    {#if sceneName}
      <span class="scene" title={`${app.scenePath ?? sceneName}${native.unsaved ? ' (not saved)' : ''}`}>
        <span class="scene-name">{sceneName}</span>
        {#if native.unsaved}<span class="unsaved" aria-label="not saved"></span>{/if}
      </span>
    {/if}
    <button class="find" onclick={() => (app.paletteOpen = true)} title="Find any command, and the keyboard shortcuts (Ctrl+K, ? or F1)">
      <Icon name="search" size={14} /><span>Commands</span><kbd>Ctrl K</kbd>
    </button>
    <button onclick={() => run('file.export')} disabled={!native.base} title={tip('file.export', 'Render an image at any resolution, a turntable or a clip, or export GLB')}>
      <Icon name="export" size={15} />Export
    </button>
  </div>
</header>

<style>
  header {
    display: grid;
    grid-template-columns: 1fr auto 1fr;
    align-items: center;
    gap: 12px;
    height: 44px;
    padding: 0 10px;
    background: var(--panel);
    border-bottom: 1px solid var(--line);
    min-width: 0;
  }

  .start,
  .end {
    display: flex;
    align-items: center;
    gap: 6px;
    min-width: 0;
  }

  .end {
    justify-content: flex-end;
  }

  .brand {
    display: flex;
    align-items: center;
    gap: 8px;
    margin-right: 6px;
    white-space: nowrap;
  }

  .mark {
    display: grid;
    place-items: center;
    width: 24px;
    height: 24px;
    border-radius: 7px;
    color: white;
    background: linear-gradient(140deg, #5aa9ff, #7a6cff);
    box-shadow: inset 0 0 0 1px rgb(255 255 255 / 0.15);
  }

  .name {
    font-weight: 600;
    letter-spacing: 0.01em;
  }

  .history {
    display: flex;
    gap: 2px;
  }

  .sep {
    width: 1px;
    height: 20px;
    background: var(--line-2);
    margin: 0 4px;
  }

  button.active {
    background: var(--panel-3);
    border-color: #414955;
  }

  .mode {
    width: 220px;
  }

  .scene {
    display: flex;
    align-items: center;
    gap: 6px;
    min-width: 0;
    max-width: 260px;
    margin-right: 4px;
    font-size: 12px;
    color: var(--muted);
  }

  .scene-name {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .unsaved {
    flex: none;
    width: 7px;
    height: 7px;
    border-radius: 50%;
    background: var(--warn);
  }

  .find {
    color: var(--muted);
    background: var(--bg);
    border-color: var(--line);
    padding-right: 6px;
  }

  .find:hover:not(:disabled) {
    color: var(--text);
  }

  .find kbd {
    margin-left: 6px;
    font-size: 10px;
  }

  /* a narrow window keeps the actions: the labels and the brand's name give way first */
  @media (max-width: 1180px) {
    .name,
    .find span,
    .find kbd {
      display: none;
    }

    .find {
      padding-right: 10px;
    }
  }

  @media (max-width: 980px) {
    .scene {
      display: none;
    }
  }
</style>
