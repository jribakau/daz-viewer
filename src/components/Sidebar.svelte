<script lang="ts">
  import { app, type Tab } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import SceneTree from './SceneTree.svelte'
  import MaterialPanel from './MaterialPanel.svelte'
  import ClothesPanel from './ClothesPanel.svelte'
  import MorphPanel from './MorphPanel.svelte'
  import PosePanel from './PosePanel.svelte'
  import AnimationPanel from './AnimationPanel.svelte'
  import LightingPanel from './LightingPanel.svelte'
  import ViewPanel from './ViewPanel.svelte'
  import RenderPanel from './RenderPanel.svelte'
  import { garments } from '../lib/garments'
  import type { WardrobeTopic } from '../lib/native/materials'

  const allTabs: { id: Tab; label: string }[] = [
    { id: 'scene', label: 'Scene' },
    { id: 'material', label: 'Material' },
    { id: 'clothes', label: 'Clothes' },
    { id: 'morphs', label: 'Morphs' },
    { id: 'pose', label: 'Pose' },
    { id: 'animation', label: 'Anim' },
    { id: 'lighting', label: 'Light' },
    { id: 'view', label: 'View' },
    { id: 'render', label: 'Render' },
  ]
  // Pose only for a figure that can be posed; Anim only for a scene with clips (an imported glTF's);
  // Clothes only while the figure the panels are for wears a garment
  const posable = $derived(native.anyPosable)
  const clips = $derived(Object.keys((native.topics.animation as { clips?: object } | undefined)?.clips ?? {}).length)
  const garmentCount = $derived(garments(native.propTopic<WardrobeTopic>('wardrobe/')?.items).length)
  const tabs = $derived(allTabs.filter((t) => (t.id !== 'pose' || posable) && (t.id !== 'animation' || clips > 0) && (t.id !== 'clothes' || garmentCount > 0)))

  $effect(() => {
    if (app.tab === 'animation' && !clips) app.tab = 'scene'
    if (app.tab === 'pose' && !posable) app.tab = 'scene'
    if (app.tab === 'clothes' && !garmentCount) app.tab = 'scene'
  })
  // What a click in the viewport picks: in the Pose tab the nearest bone of a figure, with the
  // rotate gizmo on it; in the Material and Clothes tabs the surface hit; elsewhere the prop hit,
  // with the move, rotate or scale gizmo on it. Sent only when that choice changes: a command wakes
  // RTX out of a settled refine even when the picture is the same.
  let pickSent: 'bone' | 'mesh' | 'object' | null = null
  let pickGen = 0
  // Bumped when a send fails, so the effect runs again. Capped so a renderer that keeps refusing
  // does not retry forever.
  let pickAttempt = $state(0)
  $effect(() => {
    const pick = app.tab === 'pose' ? 'bone' : app.tab === 'material' || app.tab === 'clothes' ? 'mesh' : 'object'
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

  const morphCount = $derived.by(() => {
    const channels = native.propTopic<{ channels?: object }>('morphs/')?.channels
    return channels ? Object.keys(channels).length : 0
  })
</script>

<aside>
  <nav>
    {#each tabs as t (t.id)}
      <button class:on={app.tab === t.id} onclick={() => (app.tab = t.id)}>
        {t.label}
        {#if t.id === 'morphs' && morphCount}<small>{morphCount}</small>{/if}
        {#if t.id === 'animation' && clips}<small>{clips}</small>{/if}
        {#if t.id === 'clothes' && garmentCount}<small>{garmentCount}</small>{/if}
      </button>
    {/each}
  </nav>
  <div class="body">
    {#if app.tab === 'scene'}
      <SceneTree />
    {:else if app.tab === 'material'}
      <MaterialPanel />
    {:else if app.tab === 'clothes'}
      <ClothesPanel />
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
