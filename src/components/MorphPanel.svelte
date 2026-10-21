<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'

  let filter = $state('')
  let onlyActive = $state(false)
  let tick = $state(0)
  let limit = $state(150)

  const groups = $derived.by(() => {
    void tick
    void app.version
    const set = app.model?.morphs
    if (!set) return []
    const f = filter.trim().toLowerCase()
    const out = new Map<string, typeof set.channels>()
    let shown = 0
    for (const ch of set.channels) {
      if (ch.hidden) continue
      if (onlyActive && ch.value === 0 && set.weightOf(ch.name) === 0) continue
      if (f && !ch.label.toLowerCase().includes(f) && !ch.name.toLowerCase().includes(f)) continue
      if (shown++ >= limit) break
      let g = out.get(ch.group)
      if (!g) out.set(ch.group, (g = []))
      g.push(ch)
    }
    return [...out.entries()]
  })

  const total = $derived.by(() => {
    void tick
    const set = app.model?.morphs
    if (!set) return { all: 0, active: 0 }
    const visible = set.channels.filter((c) => !c.hidden)
    return { all: visible.length, active: visible.filter((c) => c.value !== 0 || set.weightOf(c.name) !== 0).length }
  })

  /** The slider's tooltip; a morph a controller moves says where it is applied, past its own dial. */
  function titleOf(name: string): string {
    const w = app.model?.morphs.weightOf(name) ?? 0
    const dial = app.model?.morphs.get(name) ?? 0
    return Math.abs(w - dial) > 1e-4 ? `${name}: applied at ${w.toFixed(2)} with what drives it` : name
  }

  function set(name: string, v: number) {
    app.model?.morphs.set(name, v)
    tick++
  }
</script>

{#if !app.model}
  <div class="empty">No model loaded.</div>
{:else if total.all === 0}
  <div class="empty">This model has no morph targets.<br /><span class="muted">DAZ FBX exports only include morphs selected in the exporter's Morphs tab.</span></div>
{:else}
  <div class="section sticky">
    <input type="search" placeholder="Search {total.all} morphs" bind:value={filter} />
    <div class="row between">
      <label class="row muted"><input type="checkbox" bind:checked={onlyActive} /> Active only ({total.active})</label>
      <button
        class="ghost"
        disabled={total.active === 0}
        onclick={() => {
          app.model?.morphs.resetAll()
          tick++
        }}>Reset all</button
      >
    </div>
  </div>
  {#each groups as [group, channels] (group)}
    <div class="section">
      <h3>{group}</h3>
      {#each channels as ch (ch.name)}
        <Slider label={ch.label} title={titleOf(ch.name)} value={ch.value} min={ch.min} max={ch.max} oninput={(v) => set(ch.name, v)} />
      {/each}
    </div>
  {/each}
  {#if total.all > limit && !filter && !onlyActive}
    <div class="section">
      <button onclick={() => (limit += 300)}>Show more ({total.all - limit} hidden)</button>
    </div>
  {/if}
{/if}

<style>
  input[type='search'] {
    width: 100%;
    margin-bottom: 6px;
  }

  .between {
    justify-content: space-between;
  }

  .sticky {
    position: sticky;
    top: 0;
    background: var(--panel);
    z-index: 2;
  }
</style>
