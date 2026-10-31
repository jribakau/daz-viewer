<script lang="ts">
  // The surfaces of the figure or model in use, as the renderer published them ("materials/<prop>"). A change
  // goes back as `material.set`: the renderer lowers the surface to glTF again, so Real-time and RTX
  // both follow. Values a person changed are marked, and "Reset" returns a surface to what DAZ says.
  // A figure's eyes, its skin and makeup, and the hair it wears have sections of their own above the
  // surfaces (EyesSection, SkinSection, WornItemSection), as does a garment while one of its surfaces
  // is picked. A click in the viewport picks the surface under the pointer; the list groups the
  // surfaces by what they belong to: the figure, then each worn item. A prop's or garment's surface
  // takes a look (Matte, Glossy, Metal...) in one click. The values themselves are SurfaceValues,
  // shared with the Clothes tab, where a garment's maps, tiling and fabric are too (a link goes there).
  import { untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import PanelTarget from './PanelTarget.svelte'
  import SurfaceValues from './SurfaceValues.svelte'
  import EyesSection from './EyesSection.svelte'
  import SkinSection from './SkinSection.svelte'
  import WornItemSection from './WornItemSection.svelte'
  import { garmentOfSurface } from '../lib/garments'
  import { fileName } from '../lib/textureSlots'
  import { clothes } from '../lib/state/clothes.svelte'
  import { hairSets, surfaceGroups } from '../lib/wornSurfaces'
  import type { MaterialItem, MaterialsTopic, WardrobeTopic } from '../lib/native/materials'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'

  interface Selection {
    prop?: string | null
    mesh?: number
    /** The surface a click hit ("m:3"). */
    surface?: string
  }

  // the shader a surface's values came from (fv_materials.cpp shaderName); the last three are 3Delight's, translated
  const SHADERS: Record<string, string> = { iray: 'Iray Uber', pbrskin: 'PBRSkin', dazdefault: 'DAZ Default (3Delight)', ubersurface: 'UberSurface (3Delight)', aoa: 'AoA Subsurface (3Delight)' }
  const prop = $derived(native.activeProp)
  const topic = $derived(native.propTopic<MaterialsTopic>('materials/', prop?.id ?? null))
  const items = $derived((topic?.items ?? {}) as Record<string, MaterialItem>)
  // a figure's eyes: while its add-ons go on (Genesis 9's eyes are one), and then if it has any
  const eyes = $derived(prop?.kind === 'figure' && topic?.eyes && (!topic.eyes.ready || topic.eyes.surfaces?.length) ? topic.eyes : null)
  const skin = $derived(prop?.kind === 'figure' && topic?.skin && (!topic.skin.ready || topic.skin.surfaces?.length) ? topic.skin : null)
  const list = $derived(
    Object.entries(items)
      .map(([id, m]) => ({ id, m }))
      .sort((a, b) => a.m.name.localeCompare(b.m.name)),
  )
  const selection = $derived(native.topics.selection as Selection | undefined)
  const worn = $derived(prop?.kind === 'figure' ? (native.propTopic<WardrobeTopic>('wardrobe/', prop.id)?.items ?? {}) : {})
  const groups = $derived(surfaceGroups(items, worn, prop?.name || 'Figure'))
  // a hair worn as several pieces (cap, base, curls) is one section
  const hairs = $derived(hairSets(groups, worn))

  let picked = $state<string | null>(null)
  // another prop: its own surfaces
  $effect(() => {
    void prop?.id
    untrack(() => (picked = null))
  })
  // a click picks the surface it hit; selecting a mesh otherwise picks its first surface, unless the
  // one picked is on it (both eyes are one mesh). Only the selection drives this: an edit's
  // materials patch must not move the pick.
  $effect(() => {
    const surface = selection?.surface
    const mesh = selection?.mesh
    if (selection?.prop !== prop?.id) return
    untrack(() => {
      if (surface && items[surface]) {
        picked = surface
        return
      }
      if (mesh === undefined || mesh < 0) return
      if (picked && items[picked]?.meshes.includes(mesh)) return
      const hit = list.find((e) => e.m.meshes.includes(mesh))
      if (hit) picked = hit.id
    })
  })
  // DAZ names sides as the figure sees them: "Eye Left" is on the right of a front view
  const labelOf = (name: string) => (name ? name.replace(/\b(Left|Right)\b/, (side) => `${side} (figure's ${side.toLowerCase()})`) : '(unnamed)')
  const current = $derived(picked ? (items[picked] ?? null) : null)
  // the garment (or other worn piece) the picked surface is on; hairs have their sections anyway
  const pickedItem = $derived(garmentOfSurface(groups, worn, picked))
  /** The Clothes tab, on this garment and surface. */
  function openInClothes() {
    if (!prop || !pickedItem) return
    clothes.request = { prop: prop.id, garment: pickedItem.key, surface: picked }
    app.tab = 'clothes'
  }

  // An edit goes to the picked surface, or to every surface of its group: one kind (all of the
  // skin: head, body, arms, legs...), or for clothing and props ("other"), the surfaces on its meshes.
  let scope = $state<'surface' | 'group'>('surface')
  const group = $derived.by(() => {
    if (!picked || !current) return [] as string[]
    const meshes = current.meshes
    return list
      .filter((e) => (current.kind === 'other' ? e.m.kind === 'other' && e.m.meshes.some((m) => meshes.includes(m)) : e.m.kind === current.kind))
      .map((e) => e.id)
  })
  const groupLabel = $derived(current?.kind === 'other' ? 'surfaces of this item' : `${current?.kind ?? ''} surfaces`)
  const targets = $derived(scope === 'group' && group.length > 1 ? group : picked ? [picked] : [])

  // changes within a frame go as one command
  let pending: Record<string, unknown> = {}
  let scheduled = false
  function edit(values: Record<string, unknown>) {
    if (!targets.length) return
    Object.assign(pending, values)
    if (scheduled) return
    scheduled = true
    const ids = targets
    requestAnimationFrame(() => {
      scheduled = false
      const batch = pending
      pending = {}
      native.cmd('material.set', { prop: prop?.id, material: ids, values: batch }).catch((e) => console.warn('material.set', e))
    })
  }
  const reset = () => targets.length && native.cmd('material.reset', { prop: prop?.id, material: targets }).catch(() => {})
  const groupEdited = $derived(targets.some((id) => items[id]?.edited.length))
  // Ctrl+Z puts the edits back
  function resetAll() {
    native.cmd('material.reset', { prop: prop?.id }).catch((e) => app.notify(`Reset materials: ${(e as Error).message ?? e}`, 'error'))
  }
  const anyEdited = $derived(list.some((e) => e.m.edited.length))
</script>

{#if !prop}
  <PanelTarget id={null} kinds={['figure', 'model']} />
  <div class="empty">No figure or model selected.<br /><span class="muted">Select one in the Scene tab, or click it in the viewport.</span></div>
{:else if !list.length}
  <div class="empty">{prop.name} has no surfaces to edit.</div>
{:else}
  <PanelTarget id={prop.id} kinds={['figure', 'model']} />
  {#if eyes}
    {#key prop.id}<EyesSection {prop} {items} {eyes} />{/key}
  {/if}
  {#if skin}
    {#key prop.id}<SkinSection {prop} {items} {skin} />{/key}
  {/if}
  {#each hairs as h (h.key)}
    <WornItemSection {prop} pieces={h.items} worn={worn[h.key]} name={h.label} {items} surfaces={h.ids} />
  {/each}
  {#if pickedItem}
    {#key pickedItem.key}<WornItemSection {prop} pieces={[pickedItem.key]} worn={worn[pickedItem.key]} {items} surfaces={pickedItem.ids} />{/key}
  {/if}
  <Section title="Material">
    {#snippet actions()}
      {#if anyEdited}<button class="ghost" onclick={resetAll} title="Every surface of {prop.name} as it came (Ctrl+Z brings the edits back)"><Icon name="reset" size={13} />Reset all</button>{/if}
    {/snippet}
    <select class="pick" bind:value={picked} aria-label="Surface">
      <option value={null}>Choose a surface…</option>
      {#if groups.length > 1}
        {#each groups as g (g.key)}
          <optgroup label={g.kind ? `${g.label} · ${g.kind.toLowerCase()}` : g.label}>
            {#each g.ids as id (id)}
              <option value={id}>{labelOf(items[id].name)}{items[id].edited.length ? ' •' : ''}</option>
            {/each}
          </optgroup>
        {/each}
      {:else}
        {#each list as e (e.id)}
          <option value={e.id}>{labelOf(e.m.name)}{e.m.edited.length ? ' •' : ''}</option>
        {/each}
      {/if}
    </select>
    {#if !current}
      <p class="hint">Or click {prop.name} in the viewport: the surface under the pointer is picked.</p>
    {:else}
      <p class="hint">{current.kind} · {SHADERS[current.shader] ?? 'legacy shader'}</p>
      {#if current.eye?.iris && current.eye.sclera}
        <p class="hint">The iris and the white of this eye are one surface: Base color below tints both. The Eyes section above colours them apart.</p>
      {/if}
      {#if group.length > 1}
        <div class="seg scope" role="radiogroup" aria-label="Apply edits to">
          <button role="radio" aria-checked={scope === 'surface'} class:on={scope === 'surface'} onclick={() => (scope = 'surface')}>This surface</button>
          <button role="radio" aria-checked={scope === 'group'} class:on={scope === 'group'} onclick={() => (scope = 'group')} title={group.map((id) => items[id]?.name).join(', ')}>All {groupLabel} <span class="n">{group.length}</span></button>
        </div>
        {#if scope === 'group'}
          <p class="hint">Showing {current.name}'s values; a change applies to all {group.length} surfaces.</p>
        {/if}
      {/if}
      {#if pickedItem}
        <button class="link go" onclick={openInClothes} title="The Clothes tab: this garment's maps, their tiling and a fabric weave">Maps, tiling and fabric in Clothes <Icon name="chevron-right" size={12} stroke={2.2} /></button>
      {/if}
    {/if}
  </Section>

  {#if current}
    {#key picked}
      <SurfaceValues item={current} {edit} colorBaked={targets.some((id) => items[id]?.colorBaked)} reset={groupEdited ? { label: targets.length > 1 ? `Reset ${targets.length}` : 'Reset', run: reset } : null} />

      {#if current.textures.length}
        <Section title="Textures" id="material.textures" closed count={current.textures.length}>
          <ul class="tex">
            {#each current.textures as t, i (i)}<li><span class="muted">{t.label}</span><span class="file" title={t.file}>{fileName(t.file)}</span></li>{/each}
          </ul>
        </Section>
      {/if}
    {/key}
  {/if}
{/if}

<style>
  .pick {
    width: 100%;
  }

  .scope {
    margin-top: 8px;
  }

  .scope .n {
    opacity: 0.75;
    font-size: 11px;
  }

  .go {
    margin-top: 6px;
    display: inline-flex;
    align-items: center;
    gap: 2px;
  }

  .tex {
    list-style: none;
    margin: 0;
    padding: 0;
    display: grid;
    gap: 3px;
    font-size: 11.5px;
  }

  .tex li {
    display: grid;
    grid-template-columns: minmax(80px, 36%) 1fr;
    gap: 8px;
  }

  .file {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
