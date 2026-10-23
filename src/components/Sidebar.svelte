<script lang="ts">
  import { app, type Tab } from '../lib/state/app.svelte'
  import SceneTree from './SceneTree.svelte'
  import NativeSceneTree from './NativeSceneTree.svelte'
  import MaterialPanel from './MaterialPanel.svelte'
  import NativeMaterialPanel from './NativeMaterialPanel.svelte'
  import MorphPanel from './MorphPanel.svelte'
  import PosePanel from './PosePanel.svelte'
  import NativePosePanel from './NativePosePanel.svelte'
  import { native } from '../lib/state/native.svelte'
  import AnimationPanel from './AnimationPanel.svelte'
  import NativeAnimationPanel from './NativeAnimationPanel.svelte'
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
  // Pose only for figures that can be posed; animation clips cover everything else. In the native
  // scene, the renderer's figure has a pose topic when it can be posed.
  // (a replaced figure leaves its topic behind, emptied)
  const posable = $derived(
    app.settings.nativeViewport
      ? Object.entries(native.topics).some(([k, v]) => k.startsWith('pose/') && Object.keys((v as { bones?: object } | null)?.bones ?? {}).length > 0)
      : !!app.model?.rig,
  )
  // A DSON figure has no animation clips; the clips of an imported glTF do.
  const nativeClips = $derived(Object.keys((native.topics.animation as { clips?: object } | undefined)?.clips ?? {}).length)
  const tabs = $derived(allTabs.filter((t) => (t.id !== 'pose' || posable) && !(app.settings.nativeViewport && t.id === 'animation' && !nativeClips)))

  $effect(() => {
    if (app.settings.nativeViewport && app.tab === 'animation' && !nativeClips) app.tab = 'scene'
    if (app.tab === 'pose' && !posable) app.tab = 'scene'
  })
  // in the Pose tab a click on the native figure picks the nearest bone and shows the rotate gizmo
  $effect(() => {
    if (app.settings.nativeViewport && native.base) void native.cmd('view.set', { pick: app.tab === 'pose' ? 'bone' : 'mesh' }).catch(() => {})
  })

  const counts = $derived.by(() => {
    let morphs = app.model?.morphs.size ?? 0
    if (app.settings.nativeViewport) {
      const key = Object.keys(native.topics).find((k) => k.startsWith('morphs/'))
      const channels = key ? (native.topics[key] as { channels?: object } | null)?.channels : null
      morphs = channels ? Object.keys(channels).length : 0
    }
    return { morphs, animation: app.settings.nativeViewport ? nativeClips : (app.model?.animations.length ?? 0) }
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
    {#if app.tab === 'scene' && app.settings.nativeViewport}
      <NativeSceneTree />
    {:else if app.tab === 'scene'}
      <SceneTree />
    {:else if app.tab === 'material' && app.settings.nativeViewport}
      <NativeMaterialPanel />
    {:else if app.tab === 'material'}
      <MaterialPanel />
    {:else if app.tab === 'morphs'}
      <MorphPanel />
    {:else if app.tab === 'pose' && app.settings.nativeViewport}
      <NativePosePanel />
    {:else if app.tab === 'pose'}
      <PosePanel />
    {:else if app.tab === 'animation' && app.settings.nativeViewport}
      <NativeAnimationPanel />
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
