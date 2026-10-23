<script lang="ts">
  // Posing for DAZ figures: one slider per unlocked bone channel, with the figure's own limits.
  // Pose presets (.duf) open from the library or the file dialog and apply to the loaded figure.
  import { open } from '@tauri-apps/plugin-dialog'
  import { app } from '../lib/state/app.svelte'
  import { inTauri } from '../lib/ipc'
  import { loadPath } from '../lib/actions'
  import type { PoseAxis, PoseBone } from '../lib/pose/PoseRig'
  import Slider from './Slider.svelte'
  import { frameBatch } from '../lib/frameBatch'

  let filter = $state('')
  let onlyChanged = $state(false)
  let tick = $state(0)
  let openGroups = $state<Record<string, boolean>>({})

  const GROUP_ORDER = ['Figure', 'Torso', 'Head & neck', 'Left arm', 'Right arm', 'Left leg', 'Right leg', 'Face', 'Other']

  // the rig's values are plain fields and the keyed {#each} keeps the same bone objects, so the
  // template reads them through `tick` (this panel's edits) and `app.version` (presets, scene loads)
  const changed = (pb: PoseBone) => (void tick, void app.version, pb.axes.some((a) => a.value !== a.initial))
  const valueOf = (a: PoseAxis) => (void tick, void app.version, a.value)

  const groups = $derived.by(() => {
    void tick
    void app.version
    const rig = app.model?.rig
    if (!rig) return []
    const f = filter.trim().toLowerCase()
    const out = new Map<string, PoseBone[]>()
    for (const pb of rig.bones) {
      if (!pb.axes.length) continue
      if (onlyChanged && !changed(pb)) continue
      if (f && !pb.label.toLowerCase().includes(f) && !pb.name.toLowerCase().includes(f)) continue
      const list = out.get(pb.group) ?? []
      list.push(pb)
      out.set(pb.group, list)
    }
    return [...out.entries()].sort((a, b) => GROUP_ORDER.indexOf(a[0]) - GROUP_ORDER.indexOf(b[0]))
  })

  const changedCount = $derived.by(() => {
    void tick
    void app.version
    return app.model?.rig?.changed ?? 0
  })

  // slider events arrive faster than frames: the newest value of each channel is applied once per frame
  type Channel = { bone: string; kind: PoseAxis['kind']; axis: string; value: number }
  const pending = frameBatch<Channel>((latest) => {
    app.model?.rig?.setMany([...latest.values()])
    tick++
  })
  // a value still waiting when the panel closes (a tab change) is applied, not lost
  $effect(() => () => pending.flush())

  function set(pb: PoseBone, a: PoseAxis, v: number) {
    pending.push(`${pb.name}|${a.kind}|${a.axis}`, { bone: pb.name, kind: a.kind, axis: a.axis, value: v })
  }

  function axisLabel(a: PoseAxis): string {
    if (a.kind === 'rotation') return a.label
    if (a.kind === 'translation') return `Move ${a.axis.toUpperCase()}`
    return a.axis === 'general' ? 'Scale' : `Scale ${a.axis.toUpperCase()}`
  }

  const step = (a: PoseAxis) => (a.kind === 'rotation' ? 0.5 : a.kind === 'translation' ? 0.1 : 0.01)
  // free channels (figure root, hip) have huge limits; keep their sliders usable
  const range = (a: PoseAxis): [number, number] =>
    a.kind === 'rotation' ? [Math.max(a.min, -180), Math.min(a.max, 180)] : a.kind === 'translation' ? [Math.max(a.min, -200), Math.min(a.max, 200)] : [Math.max(a.min, 0), Math.min(a.max, 3)]

  async function loadPose() {
    const root = app.settings.dazLibraryRoot
    const path = await open({
      title: 'Open a DAZ pose preset',
      defaultPath: root ? `${root}/People` : undefined,
      filters: [{ name: 'DAZ pose preset', extensions: ['duf'] }],
    })
    if (typeof path === 'string') await loadPath(path)
    tick++
  }

  const isOpen = (g: string) => openGroups[g] ?? (!!filter || onlyChanged || g === 'Figure' || g === 'Torso')
  const hasEyes = $derived(app.model?.rig?.hasEyes ?? false)

  function eyesOnCamera() {
    const rig = app.model?.rig
    const camera = app.viewer?.camera
    if (!rig || !camera) return
    rig.aimEyes(camera.position)
    tick++
  }
</script>

{#if !app.model}
  <div class="empty">No model loaded.</div>
{:else if !app.model.rig}
  <div class="empty">Posing works on DAZ figures opened as .duf from the DAZ library.<br /><span class="muted">glTF and FBX models can be moved and rotated in the Scene tab.</span></div>
{:else}
  <div class="section sticky">
    <input type="search" placeholder="Search bones" bind:value={filter} />
    <div class="row between">
      <label class="row muted"><input type="checkbox" bind:checked={onlyChanged} /> Posed only ({changedCount})</label>
      <div class="row">
        {#if inTauri}<button class="ghost" onclick={loadPose} title="Apply a DAZ pose preset (.duf) to this figure">Load pose…</button>{/if}
        <button
          class="ghost"
          disabled={changedCount === 0}
          onclick={() => {
            pending.flush()
            app.model?.rig?.reset()
            tick++
          }}>Reset pose</button
        >
      </div>
    </div>
    <button class="eyes" onclick={eyesOnCamera} disabled={!hasEyes} title="Rotate the eyes so they look at the camera">Eyes on camera</button>
  </div>
  {#each groups as [group, bones] (group)}
    <details class="section" open={isOpen(group)} ontoggle={(e) => (openGroups[group] = (e.currentTarget as HTMLDetailsElement).open)}>
      <summary><h3>{group} <small class="muted">{bones.length}</small></h3></summary>
      {#if isOpen(group)}
        {#each bones as pb (pb.id)}
          <div class="bone" class:posed={changed(pb)}>
            <div class="name" title={pb.name}>{pb.label}</div>
            {#each pb.axes as a (a.kind + a.axis)}
              {@const [lo, hi] = range(a)}
              <Slider
                label={axisLabel(a)}
                title="{pb.name} {a.kind} {a.axis} ({a.min}…{a.max})"
                value={valueOf(a)}
                min={lo}
                max={hi}
                step={step(a)}
                digits={a.kind === 'scale' ? 2 : 1}
                reset={a.initial}
                oninput={(v) => set(pb, a, v)}
              />
            {/each}
          </div>
        {/each}
      {/if}
    </details>
  {/each}
{/if}

<style>
  input[type='search'] {
    width: 100%;
    margin-bottom: 6px;
  }

  .between {
    justify-content: space-between;
    flex-wrap: wrap;
  }

  .eyes {
    width: 100%;
    margin-top: 6px;
  }

  .sticky {
    position: sticky;
    top: 0;
    background: var(--panel);
    z-index: 2;
  }

  summary {
    cursor: pointer;
    list-style: none;
  }

  summary h3 {
    display: inline;
  }

  .bone {
    padding: 4px 0 6px;
    border-top: 1px solid var(--line);
  }

  .bone:first-of-type {
    border-top: none;
  }

  .name {
    font-weight: 500;
    margin-bottom: 2px;
  }

  .posed .name {
    color: var(--accent);
  }
</style>
