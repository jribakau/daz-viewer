<script lang="ts">
  import { onMount } from 'svelte'
  import Toolbar from './components/Toolbar.svelte'
  import Viewport from './components/Viewport.svelte'
  import Sidebar from './components/Sidebar.svelte'
  import Library from './components/Library.svelte'
  import Notices from './components/Notices.svelte'
  import ExportDialog from './components/ExportDialog.svelte'
  import { app } from './lib/state/app.svelte'
  import { getSettings } from './lib/ipc'

  let ready = $state(false)

  onMount(async () => {
    app.settings = await getSettings()
    app.raster.exposure = app.settings.exposure
    ready = true
  })
</script>

<div class="shell">
  <Toolbar />
  <main>
    {#if ready}
      <Viewport />
    {:else}
      <div></div>
    {/if}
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
    grid-template-columns: 1fr 340px;
    min-height: 0;
  }
</style>
