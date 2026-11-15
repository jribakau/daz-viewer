<script lang="ts">
  import { onMount, untrack } from 'svelte'
  import Toolbar from './components/Toolbar.svelte'
  import Viewport from './components/Viewport.svelte'
  import Sidebar from './components/Sidebar.svelte'
  import Library from './components/Library.svelte'
  import Notices from './components/Notices.svelte'
  import ExportDialog from './components/ExportDialog.svelte'
  import PreferencesDialog from './components/PreferencesDialog.svelte'
  import PlanetMap from './components/PlanetMap.svelte'
  import CommandPalette from './components/CommandPalette.svelte'
  import { app } from './lib/state/app.svelte'
  import { native } from './lib/state/native.svelte'
  import { library } from './lib/state/library.svelte'
  import { getSettings } from './lib/ipc'
  import { guardScene } from './lib/sceneGuard'
  import { pressed, released } from './lib/native/gesture'
  import { handleContextMenu, handleKey } from './lib/commands.svelte'
  import { isTab } from './lib/state/tabs.svelte'
  import { play } from './lib/play.svelte'

  let ready = $state(false)

  // a physical camera's exposure takes the aperture of the view's lens: a new f-stop, or a camera
  // looked through with another, sends the lighting again
  $effect(() => {
    void app.lens.fStop
    if (app.raster.exposureMode !== 'simple') untrack(() => native.sendLighting())
  })
  // below about 340 px a slider's track and the X, Y, Z fields get too narrow to use
  const SIDEBAR_MIN = 340
  const SIDEBAR_MAX = 720
  /** The tab rail at the sidebar's outer edge. */
  const RAIL = 60
  const sidebarWidth = $derived(Math.min(SIDEBAR_MAX, Math.max(SIDEBAR_MIN, app.settings.sidebarWidth)))

  // drag the sidebar's left edge to resize it; the width is saved with the settings
  function startResize(e: PointerEvent) {
    e.preventDefault()
    const handle = e.currentTarget as HTMLElement
    handle.setPointerCapture(e.pointerId)
    const startX = e.clientX
    const startW = sidebarWidth
    const move = (ev: PointerEvent) => app.updateSettings({ sidebarWidth: Math.min(SIDEBAR_MAX, Math.max(SIDEBAR_MIN, startW + startX - ev.clientX)) })
    const up = () => {
      handle.removeEventListener('pointermove', move)
      handle.removeEventListener('pointerup', up)
    }
    handle.addEventListener('pointermove', move)
    handle.addEventListener('pointerup', up)
  }

  onMount(async () => {
    app.settings = await getSettings()
    // the tab the app closed on; one that isn't offered yet (Pose before a figure) falls back to Scene
    if (isTab(app.settings.sidebarTab)) app.tab = app.settings.sidebarTab
    void library.warm()
    // the environment's name comes from what loads, not from the settings
    const saved = app.settings.lighting
    if (saved) {
      Object.assign(app.lighting, saved.light, { envName: app.lighting.envName })
      Object.assign(app.raster, saved.raster)
    }
    Object.assign(app.backdrop, app.settings.backdrop)
    ready = true
    guardScene()
  })
</script>

<svelte:window onkeydown={handleKey} oncontextmenu={handleContextMenu} onpointerdowncapture={() => pressed()} onpointerupcapture={() => released()} onpointercancelcapture={() => released()} />

<!-- play mode takes the whole window (lib/play.svelte.ts): the panels make way, kept as they were -->
<div class="shell" class:playing={play.on} style:--sidebar="{sidebarWidth + RAIL}px" style:--rail="{RAIL}px">
  <div class="chrome" class:away={play.on}><Toolbar /></div>
  <main style:grid-template-columns={play.on ? '1fr' : `1fr ${sidebarWidth + RAIL}px`}>
    {#if ready}
      <Viewport />
    {:else}
      <div></div>
    {/if}
    <div class="chrome" class:away={play.on}>
      <div class="resize" role="separator" aria-orientation="vertical" aria-label="Resize sidebar" onpointerdown={startResize} ondblclick={() => app.updateSettings({ sidebarWidth: 400 })}></div>
      <Sidebar />
    </div>
  </main>
  {#if app.libraryOpen}
    <Library />
  {/if}
  {#if app.exportOpen}
    <ExportDialog />
  {/if}
  {#if app.prefsOpen}
    <PreferencesDialog />
  {/if}
  {#if app.mapOpen}
    <PlanetMap />
  {/if}
  {#if app.paletteOpen}
    <CommandPalette />
  {/if}
  <Notices />
</div>

<style>
  .shell {
    display: grid;
    grid-template-rows: auto 1fr;
    height: 100%;
    /* a drag, such as resizing the sidebar, must not highlight labels along the way */
    user-select: none;
  }

  .shell :global(input),
  .shell :global(textarea) {
    user-select: text;
  }

  .shell.playing {
    grid-template-rows: 1fr;
  }

  /* a panel's place in the layout is its own child's (display: contents), or none while play runs */
  .chrome {
    display: contents;
  }

  .chrome.away {
    display: none;
  }

  main {
    display: grid;
    grid-template-columns: 1fr 460px;
    min-height: 0;
    position: relative;
  }

  /* a grab strip over the sidebar's border; double click restores the default width */
  .resize {
    position: absolute;
    top: 0;
    bottom: 0;
    right: var(--sidebar, 400px);
    width: 7px;
    margin-right: -3px;
    cursor: col-resize;
    z-index: 3;
  }

  .resize::after {
    content: '';
    position: absolute;
    top: 0;
    bottom: 0;
    left: 3px;
    width: 1px;
    background: transparent;
    transition: background-color 0.15s var(--ease);
  }

  .resize:hover::after,
  .resize:active::after {
    width: 2px;
    left: 2px;
    background: var(--accent);
  }
</style>
