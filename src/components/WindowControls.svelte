<script lang="ts">
  // Minimize, maximize or restore, and close: the window has no system title bar (tauri.conf.json,
  // decorations off), so the toolbar is the title bar and draws these at its right. The glyphs are
  // Windows' own caption glyphs. Close asks the window to close, so the question about an unsaved
  // scene (sceneGuard.ts) still comes first. Not drawn outside Tauri (a browser has its own frame).
  import { onMount } from 'svelte'
  import { getCurrentWindow } from '@tauri-apps/api/window'

  const win = getCurrentWindow()
  let maximized = $state(false)

  onMount(() => {
    const sync = () => void win.isMaximized().then((m) => (maximized = m))
    sync()
    const off = win.onResized(sync)
    return () => void off.then((f) => f())
  })
</script>

<div class="caption" role="group" aria-label="Window">
  <button onclick={() => void win.minimize()} title="Minimize" aria-label="Minimize">&#xE921;</button>
  <button onclick={() => void win.toggleMaximize()} title={maximized ? 'Restore' : 'Maximize'} aria-label={maximized ? 'Restore' : 'Maximize'}>
    {maximized ? '' : ''}
  </button>
  <button class="close" onclick={() => void win.close()} title="Close" aria-label="Close">&#xE8BB;</button>
</div>

<style>
  .caption {
    display: flex;
    align-self: stretch;
    margin-right: -10px;
  }

  button {
    width: 46px;
    height: 100%;
    padding: 0;
    background: transparent;
    border: none;
    border-radius: 0;
    color: var(--muted);
    font: 10px 'Segoe Fluent Icons', 'Segoe MDL2 Assets';
  }

  button:hover:not(:disabled) {
    background: var(--panel-3);
    color: var(--text);
  }

  button:active:not(:disabled) {
    background: var(--raised);
  }

  /* Windows' own close red, not the accent: the one caption button that ends something */
  .close:hover:not(:disabled) {
    background: #c42b1c;
    color: white;
  }

  .close:active:not(:disabled) {
    background: #b22a1d;
  }
</style>
