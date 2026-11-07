<script lang="ts">
  // The surfaces of the figure or model in use, as the renderer published them ("materials/<prop>"). A change
  // goes back as `material.set`: the renderer lowers the surface to glTF again. Values a person changed are marked, and each goes back to what DAZ says, alone or all at once.
  // For a figure this is its body: its own surfaces and those of its anatomy, brows and lashes
  // (wardrobe.ts), with sections of their own above them for its eyes, its skin and makeup, and the
  // brows' and lashes' colour (EyesSection, SkinSection, WornItemSection). What it has on is the
  // Wardrobe tab's: a click on that in the viewport offers a link there. A click picks the surface
  // under the pointer; the list groups the surfaces by what they belong to. A prop's surface takes a
  // look (Matte, Glossy, Metal...) in one click. The values themselves are SurfaceValues, shared with
  // the Wardrobe tab.
  import { untrack } from 'svelte'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import PanelTarget from './PanelTarget.svelte'
  import { hasSurfaces, isDaz } from '../lib/native/props'
  import SurfaceValues from './SurfaceValues.svelte'
  import SurfaceShader from './SurfaceShader.svelte'
  import SurfaceScope from './SurfaceScope.svelte'
  import EyesSection from './EyesSection.svelte'
  import SkinSection from './SkinSection.svelte'
  import WornItemSection from './WornItemSection.svelte'
  import { bodyGroups, wornGroupOf } from '../lib/wardrobe'
  import { fileName } from '../lib/textureSlots'
  import { SHADER_LABELS, surfaceGroup } from '../lib/surfaceValues'
  import { surfaceEdits } from '../lib/surfaceEdits'
  import { wardrobe } from '../lib/state/wardrobe.svelte'
  import { selectTab } from '../lib/state/tabs.svelte'
  import { hairSets, surfaceGroups } from '../lib/wornSurfaces'
  import type { MaterialItem, MaterialsTopic, SurfaceSelection, WardrobeTopic } from '../lib/native/materials'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'

  const prop = $derived(native.activeProp)
  const topic = $derived(native.propTopic<MaterialsTopic>('materials/', prop?.id ?? null))
  const items = $derived((topic?.items ?? {}) as Record<string, MaterialItem>)
  // a figure's eyes: while its add-ons go on (Genesis 9's eyes are one), and then if it has any
  const eyes = $derived(isDaz(prop?.kind) && topic?.eyes && (!topic.eyes.ready || topic.eyes.surfaces?.length) ? topic.eyes : null)
  const skin = $derived(isDaz(prop?.kind) && topic?.skin && (!topic.skin.ready || topic.skin.surfaces?.length) ? topic.skin : null)
  const list = $derived(
    Object.entries(items)
      .map(([id, m]) => ({ id, m }))
      .sort((a, b) => a.m.name.localeCompare(b.m.name)),
  )
  const selection = $derived(native.topics.get('selection') as SurfaceSelection | undefined)
  const worn = $derived(isDaz(prop?.kind) ? (native.propTopic<WardrobeTopic>('wardrobe/', prop.id)?.items ?? {}) : {})
  const groups = $derived(surfaceGroups(items, worn, prop?.name || 'Figure'))
  // the body's: a model's are all of its own
  const body = $derived(bodyGroups(groups, worn))
  const bodyItems = $derived(Object.fromEntries(body.flatMap((g) => g.ids.map((id) => [id, items[id]]))) as Record<string, MaterialItem>)
  const bodyList = $derived(list.filter((e) => e.id in bodyItems))
  // the brows and lashes, which are hair to the renderer
  const hairs = $derived(hairSets(body, worn))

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
  // what the figure has on, when a click picked a surface of it: the Wardrobe tab's
  const wornHit = $derived(wornGroupOf(groups, worn, picked))
  const current = $derived(picked && !wornHit ? (bodyItems[picked] ?? null) : null)
  /** The Wardrobe tab, on the item and surface picked. */
  function openInWardrobe() {
    if (!prop || !wornHit) return
    wardrobe.request = { prop: prop.id, item: wornHit.key, surface: picked }
    selectTab('clothes')
  }

  // An edit goes to the picked surface, or to every surface of its group, until the pick leaves it:
  // one kind of the body's (all of the skin: head, body, arms, legs...), or for a prop's, those on
  // its meshes.
  let scope = $state<'surface' | 'group'>('surface')
  const group = $derived(surfaceGroup(bodyItems, current ? picked : null))
  const groupKey = $derived(group.join())
  $effect(() => {
    void groupKey
    untrack(() => (scope = 'surface'))
  })
  const groupLabel = $derived(current?.kind === 'other' ? 'surfaces' : `${current?.kind ?? ''} surfaces`)
  const targets = $derived(scope === 'group' && group.length > 1 ? group : current && picked ? [picked] : [])
  const targetItems = $derived(targets.map((id) => items[id]).filter(Boolean))

  const edits = surfaceEdits((on, ids, values) => native.cmd('material.set', { prop: on, material: ids, values }).catch((e) => app.notify(`Could not change ${current?.name ?? 'the surface'}: ${(e as Error).message ?? e}`, 'error', 8000)))
  // what waits when the panel goes still goes, to the surfaces it was made on
  $effect(() => () => edits.flush())
  const edit = (values: Record<string, unknown>) => edits.edit(prop?.id, targets, values)

  // Ctrl+Z puts the edits back
  function resetAll() {
    edits.discard()
    native.cmd('material.reset', { prop: prop?.id, material: bodyList.map((e) => e.id) }).catch((e) => app.notify(`Reset materials: ${(e as Error).message ?? e}`, 'error'))
  }
  const anyEdited = $derived(bodyList.some((e) => e.m.edited.length))
</script>

{#if !prop}
  <PanelTarget id={null} fits={(p) => hasSurfaces(p.kind)} />
  <div class="empty">No figure or model selected.<br /><span class="muted">Select one in the Scene tab, or click it in the viewport.</span></div>
{:else if !list.length}
  <div class="empty">{prop.name} has no surfaces to edit.</div>
{:else}
  <PanelTarget id={prop.id} fits={(p) => hasSurfaces(p.kind)} />
  {#if eyes}
    {#key prop.id}<EyesSection {prop} {items} {eyes} />{/key}
  {/if}
  {#if skin}
    {#key prop.id}<SkinSection {prop} {items} {skin} />{/key}
  {/if}
  {#each hairs as h (h.key)}
    <WornItemSection {prop} pieces={h.items} worn={worn[h.key]} name={h.label} {items} surfaces={h.ids} title={h.label} fold="material.worn.hair" />
  {/each}
  <Section title="Material">
    {#snippet actions()}
      {#if anyEdited}<button class="ghost" onclick={resetAll} title="Every surface of {prop.name} as it came (Ctrl+Z brings the edits back)"><Icon name="reset" size={13} />Reset all</button>{/if}
    {/snippet}
    <select class="pick" value={current ? picked : null} onchange={(e) => (picked = e.currentTarget.value || null)} aria-label="Surface">
      <option value={null}>Choose a surface…</option>
      {#if body.length > 1}
        {#each body as g (g.key)}
          <optgroup label={g.kind ? `${g.label} · ${g.kind.toLowerCase()}` : g.label}>
            {#each g.ids as id (id)}
              <option value={id}>{labelOf(items[id].name)}{items[id].edited.length ? ' •' : ''}</option>
            {/each}
          </optgroup>
        {/each}
      {:else}
        {#each bodyList as e (e.id)}
          <option value={e.id}>{labelOf(e.m.name)}{e.m.edited.length ? ' •' : ''}</option>
        {/each}
      {/if}
    </select>
    {#if wornHit}
      <p class="hint">{prop.name} wears {wornHit.label}. <button class="link" onclick={openInWardrobe}>Edit it in Wardrobe</button></p>
    {:else if !current}
      <p class="hint">Or click {prop.name} in the viewport: the surface under the pointer is picked.</p>
    {:else}
      <p class="hint">{current.kind} · {SHADER_LABELS[current.shader] ?? 'legacy shader'}</p>
      {#if current.eye?.iris && current.eye.sclera}
        <p class="hint">The iris and the white of this eye are one surface: Base color below tints both. The Eyes section above colours them apart.</p>
      {/if}
      {#if group.length > 1}
        <SurfaceScope bind:scope count={group.length} label={groupLabel} names={group.map((id) => items[id]?.name).join(', ')} />
      {/if}
    {/if}
  </Section>

  {#if current}
    {#key picked}
      <!-- DAZ's shaders are for what is made of stuff, as the looks are; a model has no DAZ surface for them to replace -->
      {#if isDaz(prop.kind) && current.kind === 'other' && !current.fibre}<SurfaceShader prop={prop.id} item={current} {targets} />{/if}
      <SurfaceValues item={current} items={targetItems} {edit} />

      {#if current.textures.length}
        <Section title="Textures" id="material.textures" closed count={current.textures.length}>
          <ul class="tex">
            {#each current.textures as t, i (i)}<li><span class="muted">{t.label}</span><span class="file" title={t.file}>{fileName(t.file) || 'Removed'}</span></li>{/each}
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
