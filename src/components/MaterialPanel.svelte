<script lang="ts">
  // The surfaces of the figure or model in use, as the renderer published them ("materials/<prop>"). A change
  // goes back as `material.set`: the renderer lowers the surface to glTF again, so Real-time and RTX
  // both follow. Values a person changed are marked, and "Reset" returns a surface to what DAZ says.
  // A figure's eyes, its skin and makeup, and the hair it wears have sections of their own above the
  // surfaces (EyesSection, SkinSection, WornItemSection), as does a garment while one of its surfaces
  // is picked. A click in the viewport picks the surface under the pointer; the list groups the
  // surfaces by what they belong to: the figure, then each worn item. A prop's or garment's surface
  // takes a look (Matte, Glossy, Metal...) in one click.
  import { untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import Slider from './Slider.svelte'
  import PanelTarget from './PanelTarget.svelte'
  import ColorPicker from './ColorPicker.svelte'
  import EyesSection from './EyesSection.svelte'
  import SkinSection from './SkinSection.svelte'
  import WornItemSection from './WornItemSection.svelte'
  import { LIGHT_SWATCHES } from '../lib/color'
  import { LOOKS, lookOf, lookValues } from '../lib/materialLooks'
  import { hairSets, isHair, surfaceGroups } from '../lib/wornSurfaces'
  import type { MaterialItem, MaterialsTopic, WardrobeTopic } from '../lib/native/materials'

  interface Selection {
    prop?: string | null
    mesh?: number
    /** The surface a click hit ("m:3"). */
    surface?: string
  }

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
  const pickedItem = $derived(picked ? (groups.find((g) => g.key !== 'own' && g.ids.includes(picked!) && !isHair(worn[g.key]) && worn[g.key]?.kind !== 'Anatomy') ?? null) : null)
  // looks are for what is made of stuff: props and garments, not skin, eyes or hair
  const look = $derived(current && current.kind === 'other' ? lookOf(current.values, current.edited) : null)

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
  const edited = (k: string) => !!current?.edited.includes(k)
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
  <div class="section">
    <h3>Material</h3>
    <select bind:value={picked}>
      <option value={null}>Choose a material…</option>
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
      <p class="muted small">Or click {prop.name} in the viewport: the surface under the pointer is picked.</p>
    {/if}
    {#if current}
      <p class="muted small">{current.kind} · {current.shader === 'pbrskin' ? 'PBRSkin' : current.shader === 'iray' ? 'Iray Uber' : 'legacy shader'}</p>
      {#if current.eye?.iris && current.eye.sclera}
        <p class="muted small note">The iris and the white of this eye are one surface: Base color below tints both. The Eyes section above colours them apart.</p>
      {/if}
      {#if group.length > 1}
        <div class="scope" role="radiogroup" aria-label="Apply edits to">
          <label><input type="radio" bind:group={scope} value="surface" /> This surface</label>
          <label><input type="radio" bind:group={scope} value="group" /> All {groupLabel} ({group.length})</label>
        </div>
        {#if scope === 'group'}
          <p class="muted small" title={group.map((id) => items[id]?.name).join(', ')}>Showing {current.name}'s values; a change applies to all {group.length} surfaces.</p>
        {/if}
      {/if}
    {/if}
  </div>

  {#if current}
    {@const v = current.values}
    {#key picked}
      <div class="section">
        <h3>Surface {#if groupEdited}<button class="link" onclick={reset}>{targets.length > 1 ? `Reset ${targets.length}` : 'Reset'}</button>{/if}</h3>
        {#if current.kind === 'other'}
          <div class="looks" role="group" aria-label="Look">
            {#each LOOKS as l (l.key)}
              <button class:on={look === l.key} aria-pressed={look === l.key} title={l.title} onclick={() => edit(lookValues(l))}>{l.label}</button>
            {/each}
          </div>
        {/if}
        <ColorPicker label="Base color{edited('color') ? ' •' : ''}" value={v.color} oninput={(c) => edit({ color: c })} />
        <Slider label="Roughness" value={v.roughness} oninput={(x) => edit({ roughness: x })} />
        <Slider label="Metalness" value={v.metalness} oninput={(x) => edit({ metalness: x })} />
        {#if v.normalStrength !== undefined}
          <Slider label="Normal strength" value={v.normalStrength} max={3} oninput={(x) => edit({ normalStrength: x })} />
        {/if}
        {#if v.bumpStrength !== undefined}
          <Slider label="Bump strength" value={v.bumpStrength} max={2} oninput={() => {}} onchange={(x) => edit({ bumpStrength: x })} title="Baked into the normal map: applied when you let go" />
        {/if}
        <Slider label="Opacity" value={v.opacity} oninput={(x) => edit({ opacity: x })} />
        <label class="field"
          ><span>Alpha mode</span>
          <select value={v.alphaMode} onchange={(e) => edit({ alphaMode: e.currentTarget.value })}>
            <option value="opaque">Opaque</option>
            <option value="cutout">Cutout</option>
            <option value="blend">Blend (hashed)</option>
          </select>
          <span></span>
        </label>
        <label class="field"
          ><span>Double sided</span>
          <input type="checkbox" checked={v.doubleSided} onchange={(e) => edit({ doubleSided: e.currentTarget.checked })} />
          <span></span>
        </label>
      </div>

      <div class="section">
        <h3>Physical</h3>
        <Slider label="Specular" value={v.specular} oninput={(x) => edit({ specular: x })} />
        <Slider label="Clearcoat" value={v.clearcoat} oninput={(x) => edit({ clearcoat: x })} />
        {#if v.clearcoat > 0}
          <Slider label="Coat roughness" value={v.clearcoatRoughness} oninput={(x) => edit({ clearcoatRoughness: x })} />
        {/if}
        <ColorPicker label="Emissive{edited('emissive') ? ' •' : ''}" value={v.emissive} swatches={LIGHT_SWATCHES} swatchesLabel="Colour temperature" oninput={(c) => edit({ emissive: c })} />
        <Slider label="Emissive power" value={v.emissiveIntensity} max={20} step={0.1} digits={1} oninput={(x) => edit({ emissiveIntensity: x })} />
        {#if current.translucency}
          <p class="muted small">Translucency {current.translucency.toFixed(2)}: the path tracer scatters light under the skin; Real-time shows plain skin.</p>
        {/if}
      </div>

      {#if current.textures.length}
        <div class="section">
          <h3>Textures</h3>
          <ul class="tex">
            {#each current.textures as t, i (i)}<li>{t.label}: {t.file}</li>{/each}
          </ul>
        </div>
      {/if}
    {/key}
  {/if}
  {#if anyEdited}
    <div class="section"><button onclick={resetAll}>Reset all materials</button></div>
  {/if}
{/if}

<style>
  select {
    width: 100%;
  }
  .field select {
    width: auto;
  }
  .small {
    font-size: 11px;
    margin: 6px 0;
  }
  .note {
    line-height: 1.4;
  }
  .scope {
    display: flex;
    gap: 12px;
    font-size: 12px;
    margin-top: 4px;
  }
  .looks {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: 4px;
    margin-bottom: 8px;
  }
  .looks button {
    padding: 3px 4px;
    font-size: 11px;
  }
  .looks button.on {
    border-color: var(--accent-2);
  }
  .link {
    float: right;
    font-size: 11px;
    background: none;
    border: none;
    color: var(--accent, inherit);
    cursor: pointer;
  }
  .tex {
    margin: 0;
    padding-left: 16px;
    color: var(--muted);
    font-size: 11px;
    word-break: break-all;
  }
</style>
