<script lang="ts">
  import { app, type Tab } from '../lib/state/app.svelte'
  import SceneTree from './SceneTree.svelte'
  import MaterialPanel from './MaterialPanel.svelte'
  import MorphPanel from './MorphPanel.svelte'
  import PosePanel from './PosePanel.svelte'
  import AnimationPanel from './AnimationPanel.svelte'
  import LightingPanel from './LightingPanel.svelte'
  import ViewPanel from './ViewPanel.svelte'
  import RenderPanel from './RenderPanel.svelte'

  const allTabs: { id: Tab; label: string }[] = [
    { id: 'scene', label: 'Scene' },
    { id: 'material', label: 'Material' },
    { id: 'morphs', label: 'Morphs' },
    { id: 'pose', label: 'Pose' },
    { id: 'animation', label: 'Anim' },
    { id: 'lighting', label: 'Light' },
    { id: 'view', label: 'View' },
    { id: 'render', label: 'Render' },
  ]
  // Pose only for figures that can be posed; animation clips cover everything else
  const tabs = $derived(allTabs.filter((t) => t.id !== 'pose' || !!app.model?.rig))

  const counts = $derived({
    morphs: app.model?.morphs.size ?? 0,
    animation: app.model?.animations.length ?? 0,
  })
</script>

<aside>
  <nav>
    {#each tabs as t (t.id)}
      <button class:on={app.tab === t.id} onclick={() => (app.tab = t.id)}>
        {t.label}
        {#if t.id === 'morphs' && counts.morphs}<small>{counts.morphs}</small>{/if}
        {#if t.id === 'animation' && counts.animation}<small>{counts.animation}</small>{/if}
      </button>
    {/each}
  </nav>
  <div class="body">
    {#if app.tab === 'scene'}
      <SceneTree />
    {:else if app.tab === 'material'}
      <MaterialPanel />
    {:else if app.tab === 'morphs'}
      <MorphPanel />
    {:else if app.tab === 'pose'}
      <PosePanel />
    {:else if app.tab === 'animation'}
      <AnimationPanel />
    {:else if app.tab === 'lighting'}
      <LightingPanel />
    {:else if app.tab === 'view'}
      <ViewPanel />
    {:else}
      <RenderPanel />
    {/if}
  </div>
</aside>

<style>
  aside {
    display: grid;
    grid-template-rows: auto 1fr;
    min-height: 0;
    background: var(--panel);
    border-left: 1px solid var(--line);
  }

  /* labels never truncate: a narrow sidebar wraps the tabs onto a second row instead */
  nav {
    display: flex;
    flex-wrap: wrap;
    border-bottom: 1px solid var(--line);
  }

  nav button {
    flex: 1 0 auto;
    border: none;
    border-radius: 0;
    background: transparent;
    padding: 9px 6px;
    color: var(--muted);
    border-bottom: 2px solid transparent;
    font-size: 12px;
  }

  nav button:hover {
    color: var(--text);
    background: transparent;
  }

  nav button.on {
    color: var(--text);
    border-bottom-color: var(--accent);
  }

  nav small {
    color: var(--muted);
    font-size: 10px;
  }

  .body {
    overflow: auto;
    min-height: 0;
  }
</style>
