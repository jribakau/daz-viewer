<script lang="ts">
  import { onMount } from 'svelte'
  import Toolbar from './components/Toolbar.svelte'
  import Viewport from './components/Viewport.svelte'
  import NativeViewport from './components/NativeViewport.svelte'
  import Sidebar from './components/Sidebar.svelte'
  import Library from './components/Library.svelte'
  import Notices from './components/Notices.svelte'
  import ExportDialog from './components/ExportDialog.svelte'
  import { app } from './lib/state/app.svelte'
  import { getSettings } from './lib/ipc'
  import { setSkinMode } from './lib/rtx/gltf'

  let ready = $state(false)
  const SIDEBAR_MIN = 300
  const SIDEBAR_MAX = 720
  const sidebarWidth = $derived(Math.min(SIDEBAR_MAX, Math.max(SIDEBAR_MIN, app.settings.sidebarWidth)))

  // drag the sidebar's left edge to resize it; the width is saved with the settings
  function startResize(e: PointerEvent) {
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
    setSkinMode(app.settings.rtxSkinMode)
    app.raster.exposure = app.settings.exposure
    // the environment's name comes from what loads, not from the settings
    const saved = app.settings.lighting
    if (saved) {
      Object.assign(app.lighting, saved.light, { envName: app.lighting.envName })
      Object.assign(app.raster, saved.raster)
    }
    ready = true
  })
</script>

<div class="shell">
  <Toolbar />
  <main style:grid-template-columns="1fr {sidebarWidth}px" style:--sidebar="{sidebarWidth}px">
    {#if ready && app.settings.nativeViewport}
      <NativeViewport />
    {:else if ready}
      <Viewport />
    {:else}
      <div></div>
    {/if}
    <div class="resize" role="separator" aria-orientation="vertical" aria-label="Resize sidebar" onpointerdown={startResize} ondblclick={() => app.updateSettings({ sidebarWidth: 400 })}></div>
    <Sidebar />
  </main>
  {#if app.libraryOpen}
    <Library />
  {/if}
  {#if app.exportOpen}
    <ExportDialog />
  {/if}
  <Notices />
</div>

<style>
  .shell {
    display: grid;
    grid-template-rows: auto 1fr;
    height: 100%;
  }

  main {
    display: grid;
    grid-template-columns: 1fr 400px;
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

  .resize:hover {
    background: rgb(77 163 255 / 0.25);
  }
</style>
