<script module lang="ts">
  // which half the panel shows, kept across tabs and figures
  let sub = $state<'material' | 'textures'>('material')
</script>

<script lang="ts">
  // The garments the figure in use wears (clothing and worn props, not hair or anatomy): pick one in
  // the list or click it in the viewport, then one of its surfaces, or all of them at once. Material
  // is the garment's colour presets and tint (WornItemSection) and the surface's values
  // (SurfaceValues, as the Material tab has them); Textures is its maps (GarmentMaps), their tiling
  // (GarmentTiling) and a fabric weave (GarmentFabric). Everything goes as `material.set` values,
  // so undo, scene files and the edited marks follow; "Reset garment" takes all of it off.
  import { untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { clothes } from '../lib/state/clothes.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import { garmentEdited, garmentOfSurface, garments, garmentSurfaces } from '../lib/garments'
  import { surfaceGroups } from '../lib/wornSurfaces'
  import type { MaterialItem, MaterialsTopic, WardrobeTopic } from '../lib/native/materials'
  import PanelTarget from './PanelTarget.svelte'
  import WornItemSection from './WornItemSection.svelte'
  import SurfaceValues from './SurfaceValues.svelte'
  import GarmentMaps from './GarmentMaps.svelte'
  import GarmentTiling from './GarmentTiling.svelte'
  import GarmentFabric from './GarmentFabric.svelte'

  interface Selection {
    prop?: string | null
    mesh?: number
    /** The surface a click hit ("m:3"). */
    surface?: string
  }

  const figure = $derived(native.figure)
  const prop = $derived(native.prop(figure))
  const items = $derived((native.propTopic<MaterialsTopic>('materials/', figure)?.items ?? {}) as Record<string, MaterialItem>)
  const worn = $derived(native.propTopic<WardrobeTopic>('wardrobe/', figure)?.items ?? {})
  const groups = $derived(surfaceGroups(items, worn, prop?.name || 'Figure'))
  const list = $derived(garments(worn))
  const selection = $derived(native.topics.selection as Selection | undefined)

  /** The garment picked ("i:3") and its surface picked ("m:7"). */
  let chosen = $state<string | null>(null)
  let picked = $state<string | null>(null)
  // another figure: its own garments
  $effect(() => {
    void figure
    untrack(() => (chosen = picked = null))
  })
  // a click on a garment picks it and the surface hit; selecting a mesh otherwise picks its first
  // garment surface, unless the one picked is on it. A click on skin keeps the garment. Only the
  // selection drives this: an edit's materials patch must not move the pick.
  $effect(() => {
    const surface = selection?.surface
    const mesh = selection?.mesh
    if (selection?.prop !== figure) return
    untrack(() => {
      let id = surface && items[surface] ? surface : null
      if (!id && mesh !== undefined && mesh >= 0) {
        if (picked && items[picked]?.meshes.includes(mesh)) return
        id = groups.flatMap((g) => g.ids).find((s) => items[s]?.meshes.includes(mesh) && garmentOfSurface(groups, worn, s)) ?? null
      }
      const g = garmentOfSurface(groups, worn, id)
      if (!g) return
      chosen = g.key
      picked = id
    })
  })
  // the Material tab's "in Clothes" link
  $effect(() => {
    const r = clothes.request
    if (!r || r.prop !== figure) return
    untrack(() => {
      chosen = r.garment
      picked = r.surface
      clothes.request = null
    })
  })

  // the only garment needs no picking
  const garment = $derived(list.find((g) => g.key === chosen) ?? (list.length === 1 ? list[0] : null))
  const surfaces = $derived(garmentSurfaces(groups, garment?.key))
  const surface = $derived(picked && surfaces.includes(picked) ? picked : (surfaces[0] ?? null))
  const current = $derived(surface ? (items[surface] ?? null) : null)

  // an edit goes to the surface picked, or to every surface of the garment
  let scope = $state<'surface' | 'garment'>('surface')
  const targets = $derived(scope === 'garment' && surfaces.length > 1 ? surfaces : surface ? [surface] : [])
  const scoped = $derived(targets.length > 1)

  // changes within a frame go as one command, to the surfaces they were made on
  let batchIds: string[] = []
  const batch = frameBatch<unknown>((latest) => {
    const ids = batchIds
    if (!figure || !ids.length) return
    native
      .cmd('material.set', { prop: figure, material: ids, values: Object.fromEntries(latest) })
      .catch((e) => app.notify(`Could not change ${garment?.label ?? 'the garment'}: ${(e as Error).message ?? e}`, 'error', 8000))
  })
  // a value still waiting when the panel goes is dropped
  $effect(() => () => batch.discard())
  function edit(values: Record<string, unknown>) {
    if (!targets.length) return
    if (batchIds.join() !== targets.join()) {
      batch.flush()
      batchIds = targets
    }
    for (const [k, v] of Object.entries(values)) batch.push(k, v)
  }

  const surfacesEdited = $derived(targets.some((id) => items[id]?.edited.length))
  const resetSurfaces = () => {
    batch.discard()
    if (figure && targets.length) native.cmd('material.reset', { prop: figure, material: targets }).catch(() => {})
  }
  const edited = (key: string) => garmentEdited(items, garmentSurfaces(groups, key), worn[key])
  // Ctrl+Z puts the edits back
  function resetGarment() {
    if (!figure || !surfaces.length) return
    batch.discard()
    native.cmd('material.reset', { prop: figure, material: surfaces }).catch((e) => app.notify(`Could not reset ${garment?.label ?? 'the garment'}: ${(e as Error).message ?? e}`, 'error', 8000))
  }
  const garmentChanged = $derived(surfaces.some((id) => items[id]?.edited.length))
  const labelOf = (id: string) => items[id]?.name || '(unnamed)'
</script>

{#if !figure || !prop}
  <PanelTarget id={null} kinds={['figure']} />
  <div class="empty">No figure selected.<br /><span class="muted">Select one in the Scene tab, or click it in the viewport.</span></div>
{:else}
  <PanelTarget id={figure} kinds={['figure']} />
  {#if !list.length}
    <div class="empty">{prop.name} wears no clothes.</div>
  {:else}
    <div class="section">
      <h3>Garments</h3>
      <ul class="garments" aria-label="Garments">
        {#each list as g (g.key)}
          <li>
            <button class:on={garment?.key === g.key} aria-pressed={garment?.key === g.key} title={g.rel || 'From the scene file'} onclick={() => ((chosen = g.key), (picked = null))}>
              <span class="name" class:hidden={!g.visible}>{g.label}</span>
              {#if g.kind !== 'Clothing'}<small class="muted">{g.kind}</small>{/if}
              {#if edited(g.key)}<span class="mark" title="Changed">•</span>{/if}
            </button>
          </li>
        {/each}
      </ul>
      {#if !garment}
        <p class="muted small">Pick a garment, or click it on {prop.name} in the viewport.</p>
      {/if}
    </div>

    {#if garment}
      {#key garment.key}
        {#if !surfaces.length}
          <div class="empty">{garment.label} has no surfaces to edit.</div>
        {:else}
          <div class="section">
            <h3>Surface</h3>
            {#if surfaces.length > 1}
              <select value={surface} onchange={(e) => (picked = e.currentTarget.value)}>
                {#each surfaces as id (id)}
                  <option value={id}>{labelOf(id)}{items[id]?.edited.length ? ' •' : ''}</option>
                {/each}
              </select>
              <div class="scope" role="radiogroup" aria-label="Apply edits to">
                <label><input type="radio" bind:group={scope} value="surface" /> This surface</label>
                <label><input type="radio" bind:group={scope} value="garment" /> All {surfaces.length} surfaces</label>
              </div>
              {#if scoped && current}
                <p class="muted small" title={surfaces.map(labelOf).join(', ')}>Showing {current.name}'s values; a change applies to all {surfaces.length} surfaces.</p>
              {/if}
            {:else if current}
              <p class="muted small">{labelOf(surface!)}</p>
            {/if}
            <div class="seg sub" role="group" aria-label="Show">
              <button class:on={sub === 'material'} aria-pressed={sub === 'material'} onclick={() => (sub = 'material')}>Material</button>
              <button class:on={sub === 'textures'} aria-pressed={sub === 'textures'} onclick={() => (sub = 'textures')}>Textures</button>
            </div>
          </div>

          {#if current}
            {#if sub === 'material'}
              <WornItemSection prop={prop} pieces={[garment.key]} worn={worn[garment.key]} {items} surfaces={surfaces} />
              {#key surface}
                <SurfaceValues item={current} {edit} reset={surfacesEdited ? { label: scoped ? `Reset ${targets.length}` : 'Reset', run: resetSurfaces } : null} />
              {/key}
            {:else}
              {#key surface}
                <div class="section">
                  <h3>Maps</h3>
                  <GarmentMaps prop={figure} item={current} {targets} />
                </div>
                <GarmentTiling item={current} {edit} />
                <GarmentFabric item={current} {edit} />
              {/key}
            {/if}
          {/if}

          {#if garmentChanged}
            <div class="section"><button onclick={resetGarment} title="Every surface of {garment.label} as it was worn: values, maps, tiling and fabric">Reset garment</button></div>
          {/if}
        {/if}
      {/key}
    {/if}
  {/if}
{/if}

<style>
  select {
    width: 100%;
  }
  .small {
    font-size: 11px;
    margin: 6px 0;
  }
  .garments {
    list-style: none;
    margin: 0;
    padding: 0;
    display: grid;
    gap: 2px;
    max-height: 220px;
    overflow-y: auto;
  }
  .garments button {
    display: flex;
    align-items: baseline;
    gap: 6px;
    width: 100%;
    text-align: left;
    background: transparent;
    border-color: transparent;
    padding: 4px 8px;
  }
  .garments button:hover {
    background: var(--panel-2);
  }
  .garments button.on {
    background: rgb(77 163 255 / 0.12);
    border-color: var(--accent-2);
  }
  .name {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    min-width: 0;
  }
  .name.hidden {
    color: var(--muted);
    font-style: italic;
  }
  .mark {
    margin-left: auto;
    color: var(--accent);
  }
  .scope {
    display: flex;
    gap: 12px;
    font-size: 12px;
    margin-top: 6px;
  }
  .sub {
    margin-top: 10px;
  }
  .sub > button {
    flex: 1;
  }
</style>
