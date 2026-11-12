<script lang="ts">
  // The sidebar: the panel of the tab in use, and the rail of tabs at the window's edge (the prop's
  // tabs, then below a divider the world's). Pose is offered for a figure that can be posed, Anim
  // for a scene with clips (an imported glTF's), the Wardrobe and Physics while the scene has a
  // figure (tabs.svelte.ts).
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { TABS, selectTab, tabAvailable, tabCount } from '../lib/state/tabs.svelte'
  import { poseUi } from '../lib/state/poseUi.svelte'
  import Icon from './ui/Icon.svelte'
  import SceneTree from './SceneTree.svelte'
  import MaterialPanel from './MaterialPanel.svelte'
  import WardrobePanel from './WardrobePanel.svelte'
  import MorphPanel from './MorphPanel.svelte'
  import PosePanel from './PosePanel.svelte'
  import PhysicsPanel from './PhysicsPanel.svelte'
  import AnimationPanel from './AnimationPanel.svelte'
  import LightingPanel from './LightingPanel.svelte'
  import WorldPanel from './WorldPanel.svelte'
  import ViewPanel from './ViewPanel.svelte'
  import RenderPanel from './RenderPanel.svelte'

  const tabs = $derived(TABS.filter((t) => tabAvailable(t.id)))
  const objectTabs = $derived(tabs.filter((t) => !t.world))
  const worldTabs = $derived(tabs.filter((t) => t.world))
  const current = $derived(TABS.find((t) => t.id === app.tab))

  // a tab that is no longer offered (the figure went, the clips went) falls back to the Scene tab
  $effect(() => {
    if (!tabAvailable(app.tab)) app.tab = 'scene'
  })

  // What a click in the viewport picks: in the Pose tab the nearest bone of a figure, with the
  // rotate gizmo on it; in the Physics tab the same, or with Drag pulls on a figure in Physics mode
  // the part under the pointer to drag; in the Material and Wardrobe tabs the surface hit; elsewhere
  // the prop hit, with the move, rotate or scale gizmo on it. Sent only when that choice changes: a command wakes RTX out
  // of a settled refine even when the picture is the same.
  const pulling = $derived(poseUi.pull && !!native.propTopic<{ on?: boolean }>('physics/')?.on)
  let pickSent: 'bone' | 'pull' | 'mesh' | 'object' | null = null
  let pickGen = 0
  // Bumped when a send fails, so the effect runs again. Capped so a renderer that keeps refusing
  // does not retry forever.
  let pickAttempt = $state(0)
  $effect(() => {
    const pick = app.tab === 'physics' ? (pulling ? 'pull' : 'bone') : app.tab === 'pose' ? 'bone' : app.tab === 'material' || app.tab === 'clothes' ? 'mesh' : 'object'
    const base = native.base
    const attempt = pickAttempt
    if (!base) {
      pickSent = null
      return
    }
    if (pick === pickSent) return
    const sent = pick
    const gen = ++pickGen
    void native.cmd('view.set', { pick: sent }, { touch: false }).then(
      () => {
        if (gen === pickGen) pickSent = sent
      },
      () => {
        if (gen === pickGen && attempt < 2) pickAttempt = attempt + 1
      },
    )
  })
</script>

{#snippet tab(t: (typeof TABS)[number])}
  {@const count = tabCount(t.id)}
  <button class="tab" class:on={app.tab === t.id} aria-pressed={app.tab === t.id} aria-label={t.label} title={t.title} onclick={() => selectTab(t.id)}>
    <Icon name={t.icon} size={18} />
    <span class="tab-label">{t.label}</span>
    {#if count}<span class="count">{count > 999 ? `${Math.floor(count / 1000)}k` : count}</span>{/if}
  </button>
{/snippet}

<aside>
  <div class="panel" aria-label={current?.label}>
    {#if app.tab === 'scene'}
      <SceneTree />
    {:else if app.tab === 'material'}
      <MaterialPanel />
    {:else if app.tab === 'clothes'}
      <WardrobePanel />
    {:else if app.tab === 'morphs'}
      <MorphPanel />
    {:else if app.tab === 'pose'}
      <PosePanel />
    {:else if app.tab === 'physics'}
      <PhysicsPanel />
    {:else if app.tab === 'animation'}
      <AnimationPanel />
    {:else if app.tab === 'lighting'}
      <LightingPanel />
    {:else if app.tab === 'world'}
      <WorldPanel />
    {:else if app.tab === 'view'}
      <ViewPanel />
    {:else}
      <RenderPanel />
    {/if}
  </div>
  <nav aria-label="Panels">
    {#each objectTabs as t (t.id)}{@render tab(t)}{/each}
    <hr />
    {#each worldTabs as t (t.id)}{@render tab(t)}{/each}
  </nav>
</aside>

<style>
  aside {
    display: grid;
    grid-template-columns: minmax(0, 1fr) var(--rail);
    min-height: 0;
    background: var(--panel);
  }

  .panel {
    overflow: auto;
    min-height: 0;
    min-width: 0;
  }

  nav {
    display: flex;
    flex-direction: column;
    gap: 2px;
    padding: 6px 4px;
    background: var(--bg);
    overflow-y: auto;
  }

  hr {
    width: 60%;
    border: none;
    border-top: 1px solid var(--line);
    margin: 6px auto;
  }

  .tab {
    position: relative;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 3px;
    min-height: 50px;
    padding: 6px 0 5px;
    background: transparent;
    border: none;
    border-radius: var(--radius);
    color: var(--muted);
  }

  .tab:hover:not(:disabled) {
    background: var(--panel-2);
    color: var(--text);
  }

  /* the tab in use: raised, its icon in the accent */
  .tab.on {
    background: var(--panel-3);
    color: var(--text);
  }

  .tab.on :global(.icon) {
    color: var(--accent);
  }

  .tab-label {
    font-size: 10px;
    font-weight: 500;
    letter-spacing: 0.01em;
  }

  .count {
    position: absolute;
    top: 3px;
    right: 3px;
    min-width: 15px;
    padding: 0 4px;
    color: var(--muted);
    font-size: 9px;
    font-weight: 600;
    line-height: 14px;
    font-variant-numeric: tabular-nums;
  }

  .tab.on .count {
    color: var(--text);
  }
</style>
